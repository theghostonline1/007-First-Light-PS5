#!/usr/bin/env python3
"""Builds the Octopussy data directory (OCTOPUSSY_DATA) for the PS5 port.

Source: the game content JSON for game 1.3.0 (the content PS5 01.021.000 runs), extracted with
go_embed_extract.py into upstream/pc-server/data-1.3.0.

Writes:
  <content files>             as-is, read by the KNT engine (internal/knt)
  menu/mission_lists.json     Octopussy content layout, from menucontent.json
  menu/player_levels.json
  missions/<id>.json
  privacypolicy_pc_en.json    the consent dialog (served for every privacy policy file name)

usage: build_data.py SRC_DIR OUT_DIR"""
import json, os, shutil, sys

src, out = sys.argv[1], sys.argv[2]
if os.path.isdir(out):
    shutil.rmtree(out)
os.makedirs(os.path.join(out, 'menu'))
os.makedirs(os.path.join(out, 'missions'))

# privacypolicy.json is not served (privacypolicy_pc_en.json below is), so it is left out.
SKIP = {'privacypolicy.json'}
for name in sorted(os.listdir(src)):
    if name.endswith('.json') and name not in SKIP:
        with open(os.path.join(src, name), 'rb') as f:
            data = json.loads(f.read())  # refuse to copy a broken file
        if name in ('leaderboards.json', 'friend_leaderboards.json'):
            data['CurrentPlayer'] = None  # the capture's own entry; the backend fills in the player
            with open(os.path.join(out, name), 'w') as f:
                json.dump(data, f, ensure_ascii=False)
            continue
        shutil.copyfile(os.path.join(src, name), os.path.join(out, name))

with open(os.path.join(src, 'menucontent.json')) as f:
    menu = json.load(f)
def dump(rel, obj):
    with open(os.path.join(out, rel), 'w') as f:
        json.dump(obj, f, indent=2, ensure_ascii=False)
dump('menu/mission_lists.json', menu['MissionLists'])
dump('menu/player_levels.json', menu['PlayerLevels'])
for m in menu['Missions']:
    dump(f"missions/{m['id']}.json", m)

dump('privacypolicy_pc_en.json', {
    "view": "menu3.modal.ModalDialogGeneric",
    "priority": "gdprconsent",
    "type": "gdprconsent",
    "buttons": [
        {"label": "$loc UI_DIALOG_ONLINE_GDPR_CHECK_DESCRIPTION", "type": "checkbox", "icon": "check"},
        {"label": "$loc UI_DIALOG_ACCEPT", "type": "ok"},
        {"label": "$loc UI_DIALOG_DECLINE", "type": "cancel"},
    ],
    "data": {
        "title": "$loc UI_KNT_PRIVACY_POLICY_TITLE",
        "frameheightmax": 600,
        "dialogWidth": 1250,
        "typeoverride": "online",
        "information": [
            {"description": "This is a local 007 First Light server running on your own network. "
                            "Your profile and progress are stored only on your own machine."},
            {"description": "By continuing you agree to use this local server for the game's online features."},
        ],
    },
})
print(f"{len(menu['Missions'])} missions, {len(menu['MissionLists'])} mission lists -> {out}")
