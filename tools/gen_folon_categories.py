"""
Generate QuestCategories-user.json for Fallout: London from the index built by tools/folon_index.py.

Categorizes player-facing LondonWorldSpace.esm quests under a "folon.*" tree matching the
Fallout Wiki quest categories and QuestCategories-user.example.json format.

python tools/gen_folon_categories.py [--index <pickle>] [--out <path>] [--deploy <mo2_mod_dir>]
"""

import argparse
import json
import os
import pickle
import re

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
DEFAULT_INDEX = os.path.join(ROOT, 'build', 'folon', 'folon_index.pickle')
DEFAULT_OUT = os.path.join(ROOT, 'mod', 'F4SE', 'Plugins', 'NearestQuestTracker', 'folon', 'QuestCategories.json')
DEFAULT_MO2_MOD = os.path.join(os.environ.get('LOCALAPPDATA', ''), 'ModOrganizer',
                               'Fallout London', 'mods', 'Nearest Quest Tracker - Fallout London')

CATEGORIES = [
    {'key': 'folon',               'ru': 'Fallout: London',      'en': 'Fallout: London'},
    {'key': 'folon.main',          'ru': 'Основные квесты',      'en': 'Main quests'},
    {'key': 'folon.main.act1',     'ru': 'Первый акт',           'en': 'Act One'},
    {'key': 'folon.main.act2',     'ru': 'Второй акт',           'en': 'Act Two'},
    {'key': 'folon.main.angel',    'ru': 'Ангел',                'en': 'Act Three - Angel'},
    {'key': 'folon.main.fifth',    'ru': '5-я колонна',          'en': 'Act Three - 5th Column'},
    {'key': 'folon.main.camelot',  'ru': 'Камелот',              'en': 'Act Three - Camelot'},
    {'key': 'folon.main.ending',   'ru': 'Финал',                'en': 'Ending'},
    {'key': 'folon.gangwar',       'ru': 'Война банд',           'en': 'Gang War'},
    {'key': 'folon.faction',       'ru': 'Фракционные квесты',   'en': 'Faction quests'},
    {'key': 'folon.side',          'ru': 'Побочные квесты',      'en': 'Side quests'},
    {'key': 'folon.misc',          'ru': 'Разное',               'en': 'Miscellaneous'},
    {'key': 'folon.companion',     'ru': 'Квесты напарников',    'en': 'Companion quests'},
]

SKIP_RE = re.compile(
    r'(GM[A-Z]|_GM|Manager|Dialogue|KickOut|^FOLON_KO|PostQuest|_Post$|Post$|PreQuest|_Pre$|'
    r'NOTUSED|TEMPLATE|VMin|Workshop|Radio|Starter|PerksQuest|TraitsQuest|'
    r'UpdateManager|Holotape|Caravan|Trader|Folon_RE|Creature|Generic|Talk$|'
    r'RecruitmentVideo|Guitar|Returns_Policy|Demo_|PointOfNoReturn|BlockIdles|'
    r'Newspaper|WestminsterPaper|Worldspace|MQWild|MQ309Master|MQ309Troops|'
    r'LabDestruct|VaultDoor|PosterCounter|Boxing|^Followers$|^MQ101$|^Workshop|^RE)',
    re.I,
)

# Unused, cut, unreleased, or internal helper quests (same convention as CC_SKIP in gen_quest_categories.py).
SKIP = {
    'LondonWorldSpace.esm|3362FD',  # FOLON_FQSanctuary105 "Decanter" (unused)
    'LondonWorldSpace.esm|2AEA9A',  # FOLON_FQTommy101 "Stand and Deliver" (unused)
    'LondonWorldSpace.esm|2BDCC9',  # FOLON_FQTommy102 "From Lambeth With Love" (unused)
    'LondonWorldSpace.esm|2BDCC6',  # FOLON_FQVagabonds101 "Star-Cross'd Lovers" (unused)
    'LondonWorldSpace.esm|2C56AF',  # FOLON_FQCamelot103 "The Art of War" (unused)
    'LondonWorldSpace.esm|2C0D8B',  # FOLON_SQEastminster105 "Four Star Daydream" (unused)
    'LondonWorldSpace.esm|2AEA9F',  # FOLON_SQEastminster107 "Mycroft's Most Wanted" (unused)
    'LondonWorldSpace.esm|2BA810',  # FOLON_SQCroydon103 "Silly Love Songs" (unused)
    'LondonWorldSpace.esm|2AEA9B',  # FOLON_SQBromley103 "The Bishop of Bromley" (unused)
    'LondonWorldSpace.esm|2B659D',  # FOLON_SQHamlets101 "Bite the Bullet" (unused)
    'LondonWorldSpace.esm|2B84C9',  # FOLON_GW202 "Merchant of Death" (unused)
    'LondonWorldSpace.esm|2B4582',  # FOLON_GW203 "Loyalty Is A Two-Way Street" (unused)
    'LondonWorldSpace.esm|31C33B',  # Folon_LQLondon111 "London Treasure Hunt Master Quest" (unused)
    'LondonWorldSpace.esm|31C339',  # FOLON_LQLondon111A "Treasure Hunt: Cultist" (unused)
    'LondonWorldSpace.esm|31C338',  # Folon_LQLondon111B "Treasure Hunt: Junkie" (unused)
    'LondonWorldSpace.esm|31C33C',  # Folon_LQLondon111C "Treasure Hunt: Raider" (unused)
    'LondonWorldSpace.esm|31C336',  # Folon_LQLondon111D "Treasure Hunt: Beefeater" (unused)
    'LondonWorldSpace.esm|3362FB',  # FOLON_COM_BecketQuest (unreleased Last Orders DLC stub)
    'LondonWorldSpace.esm|2F11F1',  # FOLON_LQGreenwich102Pre (helper pre-quest, 0 objectives)
}

EXACT = {
    'FOLON_MQ101': 'folon.main.act1',
    'FOLON_MQ102': 'folon.main.act1',
    'FOLON_MQ103': 'folon.main.act1',
    'FOLON_MQ104': 'folon.main.act1',
    'Folon_MQ105': 'folon.main.act1',
    'FOLON_MQ106': 'folon.main.act1',
    'FOLON_MQ107': 'folon.main.act1',
    'FOLON_MQ201': 'folon.main.act2',
    'FOLON_MQ202': 'folon.main.act2',
    'FOLON_MQ203': 'folon.main.act2',
    'FOLON_MQ204': 'folon.main.act2',
    'FOLON_MQ205': 'folon.main.act2',
    'FOLON_MQEnding310': 'folon.main.ending',
    'FOLON_MQ104Boat': 'folon.misc',
    'FOLON_GMMQPerks': 'folon.side',
    'FOLON_DogmeatQuest': 'folon.companion',     # Oh Yes! (empty FULL; shows objectives in Pip-Boy/window)
    'Folon_DialogueSPSArkwright': 'folon.misc',  # Get work from Father Arkwright (empty FULL; shows objective)
}


def classify(q):
    if q.get('id') in SKIP:
        return None
    edid = (q.get('edid') or '').strip()
    if not edid:
        return None
    if edid in EXACT:
        return EXACT[edid]
    name = (q.get('full') or '').strip()
    if not name or name.startswith('<'):
        return None
    low = edid.lower()
    if SKIP_RE.search(edid):
        return None
    if 'manager' in name.lower() or 'combat lines' in name.lower():
        return None
    if low.startswith('folon_mqangel'):
        return 'folon.main.angel'
    if low.startswith('folon_mqfifth'):
        return 'folon.main.fifth'
    if low.startswith('folon_mqcamelot'):
        return 'folon.main.camelot'
    if low.startswith('folon_gw'):
        return 'folon.gangwar'
    if low.startswith('folon_com_') and (low.endswith('quest') or low.endswith('recruitment')):
        return 'folon.companion'
    if low.startswith('folon_fq'):
        return 'folon.faction'
    if low.startswith('folon_sq'):
        return 'folon.side'
    if low.startswith('folon_lq') or low.startswith('folon_lqlondon'):
        return 'folon.misc' if q.get('type') == 6 else 'folon.side'
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--index', default=DEFAULT_INDEX)
    ap.add_argument('--out', default=DEFAULT_OUT)
    ap.add_argument('--deploy', nargs='?', const=DEFAULT_MO2_MOD,
                    help='also copy generated JSON to an MO2 mod folder (default: Fallout London NQT mod)')
    a = ap.parse_args()

    if not os.path.exists(a.index):
        raise SystemExit('index not found: %s (run python tools/folon_index.py first)' % a.index)
    with open(a.index, 'rb') as f:
        ix = pickle.load(f)

    quests_out = []
    counts = {}
    for qk, q in sorted(ix['quests'].items(), key=lambda kv: (kv[1].get('edid') or '').lower()):
        cat = classify(q)
        if not cat:
            continue
        quests_out.append({'quest': qk, 'category': cat})
        counts[cat] = counts.get(cat, 0) + 1

    doc_comment = [
        'Nearest Quest Tracker: Fallout: London quest categories.',
        'Generated by tools/gen_folon_categories.py from build/folon/folon_index.pickle.',
    ]
    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    with open(a.out, 'w', encoding='utf-8', newline='\n') as f:
        f.write('{\n    "_comment": [\n%s\n    ],\n' % ',\n'.join('        ' + json.dumps(c) for c in doc_comment))
        f.write('    "categories": [\n%s\n    ],\n' % ',\n'.join('        ' + json.dumps(c, ensure_ascii=False)
                                                                   for c in CATEGORIES))
        f.write('    "quests": [\n%s\n    ]\n}\n' % ',\n'.join('        ' + json.dumps(q, ensure_ascii=False)
                                                               for q in quests_out))

    for c in CATEGORIES:
        if c['key'] in counts:
            print('  %-20s %d' % (c['key'], counts[c['key']]))
    print('%d Fallout: London quests categorized -> %s' % (len(quests_out), a.out))

    if a.deploy:
        dst = os.path.join(a.deploy, 'F4SE', 'Plugins', 'NearestQuestTracker', 'QuestCategories.json')
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        with open(a.out, 'rb') as rf, open(dst, 'wb') as wf:
            wf.write(rf.read())
        print('deployed ->', dst)


if __name__ == '__main__':
    main()
