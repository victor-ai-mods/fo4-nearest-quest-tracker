"""
Generate QuestStarts-user.json for Fallout: London from tools/folon_quest_starts.txt
and the index built by tools/folon_index.py.

Follows the same format and exterior/anchor/marker resolution as tools/gen_quest_starts.py,
treating LondonWorld (LondonWorldSpace.esm|00E701) as the root worldspace.

python tools/gen_folon_starts.py [--index <pickle>] [--out <path>] [--deploy <mo2_mod_dir>]
"""

import argparse
import json
import math
import os
import pickle
import re
from collections import deque

from gen_quest_starts import DISABLED, MAP_MARKER, PERSISTENT

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
SRC = os.path.join(HERE, 'folon_quest_starts.txt')
DEFAULT_INDEX = os.path.join(ROOT, 'build', 'folon', 'folon_index.pickle')
DEFAULT_OUT = os.path.join(ROOT, 'mod', 'F4SE', 'Plugins', 'NearestQuestTracker', 'folon', 'QuestStarts.json')
DEFAULT_MO2_MOD = os.path.join(os.environ.get('LOCALAPPDATA', ''), 'ModOrganizer',
                               'Fallout London', 'mods', 'Nearest Quest Tracker - Fallout London')

ROOT_WORLDS = {'LondonWorldSpace.esm|00E701'}

# Fallout: London faction kick-out / hostility keys (same shape as CLOSED in gen_quest_starts.py).
FOLON_CLOSED = {
    'camelot':   ([('faction', 'LondonWorldSpace.esm|19C830')], 'Камелот', 'Camelot'),
    'fifth':     ([('faction', 'LondonWorldSpace.esm|19BAD1')], '5-я колонна', '5th Column'),
    'angel':     ([('faction', 'LondonWorldSpace.esm|29A0DB')], 'Ангел', 'Angel'),
    'vagabonds': ([('faction', 'LondonWorldSpace.esm|19BB27')], 'Бродяги', 'Vagabonds'),
    'syndicate': ([('faction', 'LondonWorldSpace.esm|19BB8B')], 'Синдикат Собачьего острова', 'Isle of Dogs Syndicate'),
    'pistols':   ([('faction', 'LondonWorldSpace.esm|19BF9D')], 'Пистолз', 'Pistols'),
    'roundels':  ([('faction', 'LondonWorldSpace.esm|19BF40')], 'Раунделы', 'Roundels'),
    'tommy':     ([('faction', 'LondonWorldSpace.esm|0D4B82')], 'Томми', 'Tommies'),
}


def parse_folon_src(path):
    # Reuse the exact syntax of quest_starts.txt, swapping closed= lookup to FOLON_CLOSED.
    out = []
    with open(path, encoding='utf-8') as f:
        for n, line in enumerate(f, 1):
            body, _, comment = line.partition('#')
            parts = body.split()
            if not parts:
                continue
            e = {'quest': parts[0], 'ref': parts[1], 'after': [], 'before': [], 'radio': None, 'objective': None, 'stage': None,
                 'inside': False, 'running': False, 'closed': [], 'radiant': False, 'info': [],
                 'comment': comment.strip(), 'line': n}
            for p in parts[2:]:
                k, _, v = p.partition('=')
                if k == 'after':
                    e['after'] = [g.split('|') for g in v.split(',')]
                elif k == 'before':
                    e['before'] = v.split(',')
                elif k == 'radio':
                    e['radio'] = float(v)
                elif k in ('objective', 'stage'):
                    e[k] = int(v)
                elif p == 'inside':
                    e['inside'] = True
                elif p == 'running':
                    e['running'] = True
                elif p == 'radiant':
                    e['radiant'] = True
                elif k == 'info':
                    e['info'] = v.split(',')
                elif k == 'closed':
                    for key in v.split(','):
                        if key not in FOLON_CLOSED:
                            raise SystemExit('%s:%d: unknown closed=%s (valid: %s)'
                                             % (path, n, key, ', '.join(FOLON_CLOSED)))
                        e['closed'].append(key)
                else:
                    raise SystemExit('%s:%d: unknown field %r' % (path, n, p))
            out.append(e)
    return out


class FolonData:
    def __init__(self, ix):
        self.ix = ix
        self.refs, self.bases, self.cells, self.worlds = ix['refs'], ix['bases'], ix['cells'], ix['worlds']
        self.quest_by_edid = {q['edid'].lower(): k for k, q in ix['quests'].items() if q.get('edid')}
        self.ref_by_edid = {r['edid'].lower(): k for k, r in self.refs.items() if r.get('edid')}
        self.doors = {}
        for k, r in self.refs.items():
            if r.get('door'):
                self.doors.setdefault(self.space(r), []).append(k)

    def pointers(self, qk):
        edid = (self.ix['quests'][qk].get('edid') or '').lower()
        out = []
        for k, q in self.ix['quests'].items():
            e = (q.get('edid') or '').lower()
            if e.startswith(edid) and re.fullmatch(r'_?(misc|miscobj|pointer|miscobjectiveholder|pre)', e[len(edid):]):
                out.append(k)
        return out

    def space(self, r):
        return r['world'] or r['cell']

    def space_name(self, s):
        return self.worlds.get(s) or self.cells.get(s, {}).get('edid') or s

    def quest(self, edid):
        k = self.quest_by_edid.get(edid.lower())
        if not k:
            raise SystemExit('quest %s not found in index' % edid)
        return k

    def ref(self, s):
        if '|' in s:
            p, i = s.split('|')
            k = '%s|%06X' % (p, int(i, 16))
        else:
            k = self.ref_by_edid.get(s.lower())
        if not k or k not in self.refs:
            raise SystemExit('ref %s not found in index' % s)
        return k

    def exterior(self, rk):
        """(world, pos, anchor, path, marker) - root LondonWorld point for ref; marker is a door in its space."""
        r = self.refs[rk]
        start = self.space(r)
        if start in ROOT_WORLDS:
            return start, r['pos'], self.anchor_near(rk), [], None
        seen = {start}
        q = deque([(start, [], None)])
        while q:
            s, path, first = q.popleft()
            for dk in self.doors.get(s, ()):
                dk_ref = self.refs[dk]
                # Prefer persistent, enabled doors so the DLL can always resolve marker/anchor.
                if not (dk_ref['flags'] & PERSISTENT) or (dk_ref['flags'] & DISABLED):
                    continue
                dest = self.refs.get(dk_ref['door'])
                if not dest:
                    continue
                ns = self.space(dest)
                np = path + [dk_ref['door']]
                nf = first or dk
                if ns in ROOT_WORLDS:
                    return ns, dest['pos'], dk_ref['door'], np, nf
                if ns not in seen and len(np) < 8:
                    seen.add(ns)
                    q.append((ns, np, nf))
        raise SystemExit('no persistent door path to LondonWorld from %s (%s)' % (self.space_name(start), rk))

    def anchor_near(self, rk):
        r = self.refs[rk]
        if (r['flags'] & PERSISTENT) and not (r['flags'] & DISABLED):
            return rk
        best = {}
        for k, o in self.refs.items():
            if (o['world'] != r['world'] or (o['flags'] & DISABLED) or not (o['flags'] & PERSISTENT)
                    or k == rk or 'pos' not in o):
                continue
            d = math.dist(o['pos'][:2], r['pos'][:2])
            kind = 'marker' if o.get('base') == MAP_MARKER else 'ref'
            if d < best.get(kind, (1e18,))[0]:
                best[kind] = (d, k)
        if 'marker' in best and best['marker'][0] < 6000:
            return best['marker'][1]
        return best['ref'][1]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--index', default=DEFAULT_INDEX)
    ap.add_argument('--src', default=SRC)
    ap.add_argument('--out', default=DEFAULT_OUT)
    ap.add_argument('--deploy', nargs='?', const=DEFAULT_MO2_MOD,
                    help='also copy generated JSON to an MO2 mod folder (default: Fallout London NQT mod)')
    a = ap.parse_args()

    if not os.path.exists(a.index):
        raise SystemExit('index not found: %s (run python tools/folon_index.py first)' % a.index)
    with open(a.index, 'rb') as f:
        data = FolonData(pickle.load(f))
    src = parse_folon_src(a.src)

    starts, report, seen = [], [], set()
    for e in src:
        qk = data.quest(e['quest'])
        rk = data.ref(e['ref'])
        if (qk, rk, e['objective']) in seen:
            raise SystemExit('%d: duplicate quest/ref entry %s %s' % (e['line'], e['quest'], e['ref']))
        seen.add((qk, rk, e['objective']))
        after = [[data.quest(x) for x in g] for g in e['after']]
        before = [data.quest(x) for x in e['before']]
        r = data.refs[rk]
        entry = {'quest': qk, 'ref': rk}
        if after:
            entry['after'] = [g[0] if len(g) == 1 else g for g in after]
        if before:
            entry['before'] = before
        for k in ('objective', 'stage'):
            if e[k] is not None:
                entry[k] = e[k]
        if e['radio'] is not None:
            entry['radio'] = round(e['radio'])
        if e['running']:
            entry['running'] = True
        if e['radiant']:
            plugin = rk.split('|')[0]
            entry['radiant'] = True
            entry['info'] = [x if '|' in x else '%s|%06X' % (plugin, int(x, 16)) for x in e['info']]
        pointers = data.pointers(qk)
        if pointers:
            entry['pointers'] = pointers
        if r['sig'] == 'ACHR' and r.get('base'):
            entry['giver'] = r['base']
        if e['closed']:
            entry['closed'] = [{kind: form, 'ru': FOLON_CLOSED[key][1], 'en': FOLON_CLOSED[key][2]}
                               for key in e['closed'] for kind, form in FOLON_CLOSED[key][0]]
        where = 'loaded-only (inside)'
        if not e['inside']:
            world, pos, anchor, path, marker = data.exterior(rk)
            ar = data.refs[anchor]
            dist = math.dist(ar['pos'][:2], pos[:2]) if anchor != rk and not path else 0
            entry.update({'world': world, 'pos': [round(c) for c in pos], 'anchor': anchor})
            if marker:
                entry['marker'] = marker
            where = '%-12s %s%s' % (data.space_name(world),
                                    ' -> '.join(data.space_name(data.space(data.refs[p])) for p in path) or 'exterior',
                                    (' (anchor %s @ %d)' % (data.bases.get(ar.get('base'), {}).get('edid'), dist)) if dist else '')
        label = re.sub(r'\s+—.*', '', e['comment']).strip()
        entry['name'] = label or e['quest']
        starts.append(entry)
        base_edid = data.bases.get(r.get('base'), {}).get('edid') or '?'
        report.append('%-30s %-38s %s' % (e['quest'], base_edid[:38], where))

    doc_comment = [
        'Nearest Quest Tracker: Fallout: London quest start points.',
        'Generated by tools/gen_folon_starts.py from tools/folon_quest_starts.txt.',
        'Edit those source files and re-run the generator rather than editing this JSON directly.',
    ]
    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    with open(a.out, 'w', encoding='utf-8', newline='\n') as f:
        f.write('{\n    "_comment": [\n%s\n    ],\n' % ',\n'.join('        ' + json.dumps(c) for c in doc_comment))
        f.write('    "starts": [\n%s\n    ]\n}\n' % ',\n'.join('        ' + json.dumps(s, ensure_ascii=False)
                                                               for s in starts))
    print('\n'.join(report))
    print('%d Fallout: London start points -> %s' % (len(starts), a.out))

    if a.deploy:
        dst = os.path.join(a.deploy, 'F4SE', 'Plugins', 'NearestQuestTracker', 'QuestStarts.json')
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        with open(a.out, 'rb') as rf, open(dst, 'wb') as wf:
            wf.write(rf.read())
        print('deployed ->', dst)


if __name__ == '__main__':
    main()
