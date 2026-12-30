"""
Index LondonWorldSpace.esm for Fallout London quest starts and categories.

Reads LondonWorldSpace.esm (and optionally Fallout4.esm? No - Fallout4.esm|000010 is
referenced directly as the map marker base) and saves a pickle with the same shape
as tools/esm_index.py, plus non-localized FULL names and worldspace parent links:
  quests  : QUST - EDID, FULL (string), type, flags, stages, objectives, aliases
  infos   : INFO - owning quest (via DIAL QNAM), speaker (ANAM), TIQS, conds, frag
  refs    : ACHR (all), persistent REFR, and placed BOOK/TERM/ACTI/CONT
  bases   : EDID, FULL (string), sig, ACBS npcflags (for NPC_)
  cells   : CELL - EDID, FULL (string), world (None for interiors)
  worlds  : WRLD - EDID, parent (WNAM)
  dials   : DIAL - QNAM

Form keys everywhere are "Plugin.esm|XXXXXX" (local 24-bit ID without load-order byte).

python tools/folon_index.py [--game <path>] [--out <pickle>]
"""

import argparse
import os
import pickle
import struct
import zlib

from esm_index import COMPRESSED, FORM_PARAM_FUNCS, GRP, REC, SUB, CTDA, subrecords, u32

DEFAULT_GAME = os.environ.get('FO4_PATH', r'G:\SteamLibrary\steamapps\common\Fallout 4')
ESM_NAME = 'LondonWorldSpace.esm'
DEFAULT_OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                           'build', 'folon', 'folon_index.pickle')

WANT_BASE = {b'NPC_', b'ACTI', b'DOOR', b'STAT', b'CONT', b'FURN', b'TERM', b'MISC', b'BOOK', b'NOTE',
             b'TACT', b'LIGH', b'FLOR', b'IDLM', b'MSTT', b'ALCH', b'WEAP', b'ARMO', b'KEYM', b'SCOL',
             b'FACT'}
NONPERSISTENT_REFR_BASES = {'BOOK', 'TERM', 'CONT'}
PERSISTENT = 0x400


def zstr_utf8(p):
    return p.rstrip(b'\x00').decode('utf-8', 'replace') if p else None


def decode_full(p, localized):
    if localized:
        return u32(p) if len(p) == 4 else None
    return zstr_utf8(p)


class FolonIndexer:
    def __init__(self):
        self.quests, self.infos, self.refs, self.bases = {}, [], {}, {}
        self.cells, self.worlds, self.world_parents, self.dials = {}, {}, {}, {}
        self.localized = False
        self.name = ''
        self.masters = []

    def key(self, fid):
        if fid == 0:
            return None
        idx = fid >> 24
        return '%s|%06X' % (self.masters[idx] if idx < len(self.masters) else self.name, fid & 0xFFFFFF)

    def load(self, path):
        self.name = os.path.basename(path)
        with open(path, 'rb') as f:
            buf = f.read()
        sig, size, flags, fid, *_ = REC.unpack_from(buf, 0)
        self.localized = bool(flags & 0x80)
        self.masters = [zstr_utf8(p) for t, p in subrecords(buf[24:24 + size]) if t == b'MAST']
        # Two passes: collect bases first so non-persistent REFR filtering always sees its base sig.
        self._pass(buf, 24 + size, len(buf), bases_only=True)
        self._pass(buf, 24 + size, len(buf), bases_only=False)

    def _pass(self, buf, start, end, bases_only):
        stack = [(start, end, None, None, None)]
        while stack:
            pos, limit, world, cell, dial = stack.pop()
            while pos + 24 <= limit:
                sig, size, flags, fid, *_ = REC.unpack_from(buf, pos)
                if sig == b'GRUP':
                    _, gsize, label, gtype, _ = GRP.unpack_from(buf, pos)
                    w, c, dl = world, cell, dial
                    if gtype == 1:
                        w = self.key(label)
                    elif gtype in (6, 8, 9, 10):
                        c = self.key(label)
                    elif gtype == 7:
                        dl = self.key(label)
                    elif gtype == 0:
                        w = None
                    # Push remainder first so traversal stays in file order.
                    stack.append((pos + gsize, limit, world, cell, dial))
                    pos = pos + 24
                    limit = pos + gsize - 24
                    world, cell, dial = w, c, dl
                    continue
                body = buf[pos + 24:pos + 24 + size]
                pos += 24 + size
                if bases_only:
                    if sig in WANT_BASE:
                        if flags & COMPRESSED:
                            body = zlib.decompress(body[4:])
                        self._base(sig, self.key(fid), body)
                    continue
                if sig in (b'REFR', b'ACHR', b'QUST', b'INFO', b'DIAL', b'CELL', b'WRLD'):
                    if flags & COMPRESSED:
                        body = zlib.decompress(body[4:])
                    if sig == b'REFR' and not (flags & PERSISTENT):
                        base_raw = next((p for t, p in subrecords(body) if t == b'NAME'), None)
                        if not base_raw:
                            continue
                        base_sig = self.bases.get(self.key(u32(base_raw)), {}).get('sig')
                        if base_sig not in NONPERSISTENT_REFR_BASES:
                            continue
                    self._record(sig, flags, self.key(fid), body, world, cell, dial)

    def _base(self, sig, k, body):
        b = {'sig': sig.decode(), 'plugin': self.name}
        for t, p in subrecords(body):
            if t == b'EDID':
                b['edid'] = zstr_utf8(p)
            elif t == b'FULL':
                b['full'] = decode_full(p, self.localized)
            elif t == b'ACBS' and sig == b'NPC_':
                b['npcflags'] = u32(p)
        self.bases.setdefault(k, b)

    def _record(self, sig, flags, k, body, world, cell, dial):
        if sig in (b'REFR', b'ACHR'):
            r = {'sig': sig.decode(), 'flags': flags, 'cell': cell, 'world': world, 'plugin': self.name}
            for t, p in subrecords(body):
                if t == b'NAME':
                    r['base'] = self.key(u32(p))
                elif t == b'DATA' and len(p) >= 24:
                    r['pos'] = struct.unpack_from('<3f', p, 0)
                elif t == b'EDID':
                    r['edid'] = zstr_utf8(p)
                elif t == b'XTEL' and len(p) >= 4:
                    r['door'] = self.key(u32(p))
                elif t == b'XLOC':
                    r['locked'] = True
            self.refs[k] = r
        elif sig == b'CELL':
            c = {'world': world, 'plugin': self.name}
            for t, p in subrecords(body):
                if t == b'EDID':
                    c['edid'] = zstr_utf8(p)
                elif t == b'FULL':
                    c['full'] = decode_full(p, self.localized)
            self.cells.setdefault(k, c)
        elif sig == b'WRLD':
            for t, p in subrecords(body):
                if t == b'EDID':
                    self.worlds[k] = zstr_utf8(p)
                elif t == b'WNAM' and len(p) == 4:
                    self.world_parents[k] = self.key(u32(p))
        elif sig == b'DIAL':
            for t, p in subrecords(body):
                if t == b'QNAM' and len(p) == 4:
                    self.dials[k] = self.key(u32(p))
        elif sig == b'INFO':
            self._info(k, body, dial)
        elif sig == b'QUST':
            self._quest(k, body)

    def _conds(self, subs):
        out = []
        for t, p in subs:
            if t == b'CTDA' and len(p) >= 32:
                op, _, val, func, _, p1, p2, runon, _, ref, _ = CTDA.unpack_from(p)
                c = {'op': op >> 5, 'or': bool(op & 1), 'glob': bool(op & 4),
                     'val': val if op & 4 else struct.unpack('<f', struct.pack('<I', val))[0],
                     'func': func, 'p1': p1, 'p2': p2, 'runon': runon, 'ref': ref}
                if func in FORM_PARAM_FUNCS:
                    c['p1'] = self.key(p1)
                out.append(c)
        return out

    def _info(self, k, body, dial):
        subs = list(subrecords(body))
        i = {'id': k, 'dial': dial, 'plugin': self.name, 'frag': False}
        for t, p in subs:
            if t == b'EDID':
                i['edid'] = zstr_utf8(p)
            elif t == b'ANAM' and len(p) == 4:
                i['speaker'] = self.key(u32(p))
            elif t == b'TIQS' and len(p) == 4:
                i['tiqs'] = struct.unpack('<hh', p)
            elif t == b'VMAD':
                i['frag'] = True
            elif t == b'DNAM' and len(p) == 4:
                i['shared'] = self.key(u32(p))
            elif t == b'TSCE' and len(p) == 4:
                i['scene'] = self.key(u32(p))
        i['conds'] = self._conds(subs)
        self.infos.append(i)

    def _quest(self, k, body):
        q = {'id': k, 'plugin': self.name, 'stages': [], 'objectives': [], 'aliases': []}
        cur_obj = cur_alias = None
        for t, p in subrecords(body):
            if t == b'EDID':
                q['edid'] = zstr_utf8(p)
            elif t == b'FULL':
                q['full'] = decode_full(p, self.localized)
            elif t == b'DNAM' and len(p) >= 12:
                fl, prio, _, delay, typ = struct.unpack_from('<HBBfI', p)
                q['flags'], q['priority'], q['type'] = fl, prio, typ
            elif t == b'INDX' and len(p) >= 3:
                idx, fl = struct.unpack_from('<HB', p)
                q['stages'].append((idx, fl))
            elif t == b'QOBJ' and len(p) >= 2:
                cur_obj = {'index': struct.unpack('<H', p)[0], 'targets': []}
                q['objectives'].append(cur_obj)
            elif t == b'QSTA' and cur_obj is not None and len(p) >= 4:
                cur_obj['targets'].append(struct.unpack_from('<i', p, 0)[0])
            elif t == b'NNAM' and cur_obj is not None:
                cur_obj['text'] = decode_full(p, self.localized)
            elif t in (b'ALST', b'ALLS', b'ALCS') and len(p) >= 4:
                cur_obj = None
                cur_alias = {'kind': t.decode(), 'id': u32(p)}
                q['aliases'].append(cur_alias)
            elif cur_alias is not None:
                if t == b'ALID':
                    cur_alias['name'] = zstr_utf8(p)
                elif t == b'FNAM' and len(p) >= 4:
                    cur_alias['flags'] = u32(p)
                elif t == b'ALFR' and len(p) >= 4:
                    cur_alias['forced'] = self.key(u32(p))
                elif t == b'ALUA' and len(p) >= 4:
                    cur_alias['unique'] = self.key(u32(p))
                elif t == b'ALFL' and len(p) >= 4:
                    cur_alias['location'] = self.key(u32(p))
                elif t == b'ALEQ' and len(p) >= 4:
                    cur_alias['extquest'] = self.key(u32(p))
                elif t == b'ALEA' and len(p) >= 4:
                    cur_alias['extalias'] = struct.unpack_from('<i', p, 0)[0]
        self.quests[k] = q


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--game', default=DEFAULT_GAME)
    ap.add_argument('--esm', help='path to LondonWorldSpace.esm (overrides --game)')
    ap.add_argument('--out', default=DEFAULT_OUT)
    a = ap.parse_args()
    esm_path = a.esm or os.path.join(a.game, 'Data', ESM_NAME)
    if not os.path.exists(esm_path):
        raise SystemExit('ESM not found: %s' % esm_path)
    print('reading', esm_path, flush=True)
    ix = FolonIndexer()
    ix.load(esm_path)
    data = {k: getattr(ix, k) for k in
            ('quests', 'infos', 'refs', 'bases', 'cells', 'worlds', 'world_parents', 'dials', 'localized')}
    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    with open(a.out, 'wb') as f:
        pickle.dump(data, f, protocol=pickle.HIGHEST_PROTOCOL)
    print({k: (len(v) if isinstance(v, (dict, list)) else v) for k, v in data.items()})
    print('wrote', a.out)


if __name__ == '__main__':
    main()
