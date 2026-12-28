#!/usr/bin/env python3
"""End-to-end check of the PS5 path on the Mac: the game's requests go to bond-server (host
build, the same proxy code the console runs) and on to a throwaway Octopussy with the 1.3.0
content. Requests are shaped like the PS5 client's: the form login without a form Content-Type,
and no Authorization header after login (the client only sends it over https/wss; the proxy
re-attaches the token it saw in the /oauth/token response).

usage: tests/ps5_e2e.py            (needs `scripts/backend.sh build` and `make -C server host`)
       tests/ps5_e2e.py --local    bond-server's own backend (no upstream), the PS5-only setup
RECORD=<file> writes every exchange as JSON lines, to diff the two modes.
"""
import json, os, shutil, signal, subprocess, sys, tempfile, time, urllib.error, urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OCTO_BIN = os.path.join(ROOT, 'runtime', 'octopussy')
DATA = os.path.join(ROOT, 'server', 'content')
PROXY_BIN = os.path.join(ROOT, 'server', 'build', 'bond-server-host')
OCTO_PORT, PROXY_PORT = 18417, 18007
BASE = f'http://127.0.0.1:{PROXY_PORT}'

LOCAL = '--local' in sys.argv
RECORD = open(os.environ['RECORD'], 'w') if os.environ.get('RECORD') else None
passed = failed = 0
def check(name, ok, detail=''):
    global passed, failed
    if ok:
        passed += 1
    else:
        failed += 1
        print(f'FAIL {name} {detail}'[:600])

def req(method, path, body=None, headers=None, raw=False):
    data = None
    h = {'Accept': 'application/json', 'User-Agent': 'knt/1.0 (PlayStation 5) sceCURL'}
    if isinstance(body, (dict, list)):
        data = json.dumps(body).encode()
        h['Content-Type'] = 'application/json'
    elif isinstance(body, str):
        data = body.encode()  # the login form, sent with no form Content-Type like the game
    h.update(headers or {})
    r = urllib.request.Request(BASE + path, data=data, headers=h, method=method)
    try:
        with urllib.request.urlopen(r, timeout=15) as resp:
            b = resp.read()
            out = resp.status, dict(resp.headers), (b if raw else (json.loads(b) if b.strip() else None))
    except urllib.error.HTTPError as e:
        out = e.code, dict(e.headers), e.read()
    if RECORD:
        rb = out[2].decode('utf-8', 'replace') if isinstance(out[2], bytes) else out[2]
        RECORD.write(json.dumps({'req': [method, path, body], 'status': out[0], 'body': rb}) + '\n')
    return out

def svc(service, method, body=None):
    return req('POST', f'/services/{service}/{method}', body if body is not None else {})

def wait(url):
    for _ in range(100):
        try:
            urllib.request.urlopen(url, timeout=1)
            return True
        except Exception:
            time.sleep(0.1)
    return False

def main():
    for p in ((PROXY_BIN, os.path.join(DATA, 'menucontent.json')) if LOCAL else (OCTO_BIN, PROXY_BIN, os.path.join(DATA, 'menucontent.json'))):
        if not os.path.exists(p):
            sys.exit(f'missing {p}: run scripts/backend.sh build and make -C server host')
    tmp = tempfile.mkdtemp(prefix='bond-e2e-')
    procs = []
    try:
        env = dict(os.environ, OCTOPUSSY_ADDR=f'127.0.0.1:{OCTO_PORT}', OCTOPUSSY_DATA=DATA,
                   OCTOPUSSY_DB=os.path.join(tmp, 'e2e.db'), OCTOPUSSY_DEV='false')
        if not LOCAL:
            procs.append(subprocess.Popen([OCTO_BIN], cwd=tmp, env=env, stdout=open(os.path.join(tmp, 'octo.log'), 'w'),
                                          stderr=subprocess.STDOUT))
        cfg = os.path.join(tmp, 'config.ini')
        with open(cfg, 'w') as f:
            backend = '' if LOCAL else f'upstream = http://127.0.0.1:{OCTO_PORT}\n'
            f.write(f'port = {PROXY_PORT}\nbind = 127.0.0.1\n{backend}'
                    f'data_dir = {tmp}/bond\npatch = false\nlog_level = debug\n')
        procs.append(subprocess.Popen([PROXY_BIN, cfg], cwd=tmp, stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT))
        if not ((LOCAL or wait(f'http://127.0.0.1:{OCTO_PORT}/health')) and wait(f'{BASE}/healthz')):
            sys.exit('servers did not start, see ' + tmp)
        run()
    finally:
        for p in procs:
            p.send_signal(signal.SIGTERM)
            p.wait(timeout=5)
        if failed:
            print('logs kept in', tmp)
        else:
            shutil.rmtree(tmp, ignore_errors=True)
    print(f'{passed} passed, {failed} failed')
    sys.exit(1 if failed else 0)

def run():
    # --- discovery
    st, _, cfg = req('GET', '/config/ps4-prod/1_3_1?issuer=256')
    v = (cfg or {}).get('Versions', [{}])[0]
    check('config 200', st == 200, st)
    check('config Name echoes ps4-prod', v.get('Name') == 'ps4-prod', v.get('Name'))
    check('config GAME_VER echoes 1.3.1', v.get('GAME_VER') == '1.3.1', v.get('GAME_VER'))
    sv = v.get('SERVER_VER', {})
    check('services point back at the proxy', sv.get('Authentication', {}).get('AuthenticationHost') == BASE,
          sv.get('Authentication'))
    check('oauth path has no leading slash', sv.get('GlobalAuthentication', {}).get('OAuthPath') == 'oauth/token')
    st, _, root = req('GET', '/?issuer=256')
    check('GET / serves the ps4-prod config', st == 200 and root['Versions'][0]['Name'] == 'ps4-prod', st)
    st, _, oc = req('GET', '/files/onlineconfig.json')
    check('websockets off', st == 200 and oc['Online']['WebSocketsEnabled'] is False, oc)
    for m in ('HEAD', 'GET'):
        st, h, pp = req(m, '/files/privacypolicy/knt/privacypolicy.json', raw=True)
        check(f'privacy policy {m}', st == 200 and any(k.lower() == 'x-ms-meta-version' for k in h), (st, h))
    check('privacy policy has Accept', b'UI_DIALOG_ACCEPT' in pp)
    st, _, _ = req('GET', '/ping', raw=True)
    check('ping', st == 200, st)

    # --- login (no form Content-Type, the game's "lie")
    form = ('grant_type=external_psn&psn_userid=1234567890123456789&pId=&authcode=bond-ps5-local-1'
            '&psn_issuerid=256&psn_onlineid=JamesBond007&fsp=false&product_id=EP3969-PPSA11386_00-007FIRSTLIGHT000'
            '&psn_cid=&buildid=1&locale=en&rgn=eu&gs=ps4-prod_1')
    st, _, tok = req('POST', '/oauth/token', form)
    check('oauth 200', st == 200 and tok.get('token_type') == 'bearer' and tok.get('access_token'), (st, tok))

    # --- everything after login comes without Authorization
    st, _, init = req('GET', '/authentication/api/configuration/Init?configName=ps4-prod&lockedContentDisabled=false'
                             '&isFreePrologueUser=false&isIntroPackUser=false&isFullExperienceUser=true')
    check('Init 200 without Authorization (proxy attaches it)', st == 200, (st, init))
    if st != 200:
        return
    profile = init['profileid']
    check('Init blob config', init['blobconfig']['bloburl'].startswith(BASE) and init['blobconfig']['blobsig'])
    check('Init legacy token names psn', '-psn-' in init['token'], init['token'])

    st, _, diff = svc('AuthenticationService', 'GetBlobOfflineCacheDatabaseDiff', {'productVersion': '1, 3, 1, 0'})
    check('offline cache diff', st == 200, (st, diff))
    st, _, menu = svc('KntAggregateService', 'GetMenuContent')
    check('menu content has the 1.3.0 missions', st == 200 and len(menu.get('Missions', [])) == 71, st)
    st, _, prog = svc('KntProfileService', 'GetPlayerProgression')
    check('new player progression', st == 200 and prog['PlayerProgression'] == {'Xp': 0, 'Level': 1}, prog)
    st, _, inv = svc('KntInventoryService', 'GetInventory')
    intel0 = next((w.get('Amount', w.get('Balance')) for w in inv.get('Wallet', []) if 'ntel' in json.dumps(w)), None)
    check('inventory', st == 200 and 'UnlockableItems' in inv, (st, str(inv)[:200]))
    st, _, unl = svc('KntInventoryService', 'GetUnlockables')
    check('unlockables', st == 200 and len(unl) >= 100, (st, len(unl or [])))
    st, _, ch = svc('KntProgressionService', 'GetChallenges')
    check('challenges', st == 200 and len(ch) >= 300, (st, len(ch or [])))
    st, _, mos = svc('KntProgressionService', 'GetChallengeMosaic')
    check('challenge mosaic', st == 200, st)
    st, _, _ = svc('KntProfileService', 'SetClientEntitlements', {'entitlements': ['EP3969-PPSA11386_00-007FIRSTLIGHT000']})
    check('set client entitlements', st == 200, st)
    st, _, ents = svc('KntProfileService', 'GetEntitlements')
    check('PSN entitlements echo what the client reported',
          st == 200 and ents['PlatformEntitlements'] == ['EP3969-PPSA11386_00-007FIRSTLIGHT000'], ents)
    st, _, rp = svc('SharedProfileService', 'ResolveProfiles', {'profileIDs': [profile]})
    check('own profile resolves with PSN name', st == 200 and rp[0]['Gamertag'] == 'JamesBond007'
          and rp[0]['LinkedAccounts'].get('ps4') == '1234567890123456789', rp)
    st, _, fc = svc('SharedProfileService', 'GetFriendsCount')
    check('friends count', st == 200, st)
    st, _, _ = svc('CustomProfileDataService', 'Write', {'key': 'e2e', 'data': '{"a":1}'})
    st2, _, cpd = svc('CustomProfileDataService', 'ReadAll')
    check('custom profile data', st in (200, 204) and st2 == 200 and 'e2e' in json.dumps(cpd), (st, st2, cpd))

    # --- TacSim escalation: Clover Midge, 3 tiers
    group = next(m for m in menu['Missions'] if (m.get('Group') or {}).get('Children'))
    tiers = group['Group']['Children']
    st, _, gfp = svc('KntSessionService', 'GetForPlay', {'missionId': tiers[0]})
    check('GetForPlay tier 1', st == 200 and gfp['Dynamic'].get('NewSessionId'), (st, str(gfp)[:300]))
    grp = gfp['Dynamic']['Progression'].get('Group') or {}
    check('tier 1 of 3 offered', grp.get('CurrentTier') == 1 and grp.get('MaxTier') == len(tiers), grp)
    check('mission static payload', gfp['Static']['Mission']['id'] == tiers[0])
    sid = gfp['Dynamic']['NewSessionId']
    st, _, stop = svc('KntSessionService', 'StopSession', {'sessionId': sid, 'gameTime': 312.5, 'score': 45210,
                                                          'scoreDetails': {'Time': 12000, 'Precision': 20000, 'Flair': 13210}})
    check('StopSession', st == 200, (st, stop))
    rw = stop.get('Rewards', {})
    check('first clear pays XP and the tier Intel', rw.get('Xp', 0) >= 1500 and rw.get('Intel') == 100, rw)
    sp = stop.get('SessionProgression', {})
    check('progression moved', sp.get('New', {}).get('Xp', 0) > sp.get('Old', {}).get('Xp', 0), sp)
    check('stop reason completed', stop.get('StopReason') == 0, stop.get('StopReason'))
    check('tier 1 reported as MissionTier 1', stop.get('MissionTier') == 1, stop.get('MissionTier'))
    check('tier 1 progression reported', any(p.get('MissionId') == tiers[0] for p in stop.get('MissionProgressions', [])),
          stop.get('MissionProgressions'))
    st, _, hub = svc('KntSessionService', 'GetForPlay', {'missionId': ''})
    check('hub shows the last session result', st == 200 and (hub['Dynamic'].get('SessionResult') or {}).get('MissionId') == tiers[0],
          str(hub)[:300])
    st, _, gfp2 = svc('KntSessionService', 'GetForPlay', {'missionId': tiers[1]})
    check('tier 2 unlocked', (gfp2['Dynamic']['Progression'].get('Group') or {}).get('CurrentTier') == 2,
          gfp2['Dynamic']['Progression'])
    st, _, prog2 = svc('KntProfileService', 'GetPlayerProgression')
    check('XP persisted', prog2['PlayerProgression']['Xp'] == sp['New']['Xp'], (prog2, sp))
    # replay tier 1: Intel again, no XP
    st, _, g = svc('KntSessionService', 'GetForPlay', {'missionId': tiers[0]})
    st, _, again = svc('KntSessionService', 'StopSession', {'sessionId': g['Dynamic']['NewSessionId'], 'gameTime': 200,
                                                           'score': 50000, 'scoreDetails': {'Time': 15000, 'Precision': 20000, 'Flair': 15000}})
    check('replay pays no XP', again['Rewards']['Xp'] == 0 and again['Rewards']['Intel'] == 100, again['Rewards'])
    check('previous score reported', again.get('PreviousScore') == 45210, again.get('PreviousScore'))
    st, _, menu2 = svc('KntAggregateService', 'GetMenuContent')
    check('menu carries mission progressions', any(p.get('MissionId') == tiers[0] for p in menu2.get('MissionProgressions', [])))
    # the escalation trophies read MissionTier: the last tier must say so
    st, _, g3 = svc('KntSessionService', 'GetForPlay', {'missionId': tiers[-1]})
    st, _, stop3 = svc('KntSessionService', 'StopSession', {'sessionId': g3['Dynamic']['NewSessionId'], 'gameTime': 250,
                                                           'score': 30000, 'scoreDetails': {'Time': 10000, 'Precision': 10000, 'Flair': 10000}})
    check(f'tier {len(tiers)} reported as MissionTier {len(tiers)}', st == 200 and stop3.get('MissionTier') == len(tiers),
          (st, stop3.get('MissionTier')))
    # --- leaderboard: the stand-in field plus the player's best, one page at a time
    lbq = {'missionId': tiers[0], 'profileId': profile, 'pageSize': 10}
    st, _, lb = svc('KntLeaderboardService', 'GetLeaderboards', dict(lbq, page=0))
    check('leaderboard page 0', st == 200 and len(lb['Entries']) == 10 and lb['HasMore'], (st, str(lb)[:200]))
    me = lb.get('CurrentPlayer') or {}
    check('player ranked by best score', me.get('ProfileId') == profile and me.get('Score') == 50000 and me.get('Rank', 0) > 1, me)
    st, _, lb1 = svc('KntLeaderboardService', 'GetLeaderboards', dict(lbq, page=1))
    check('leaderboard page 1 is the rest', st == 200 and len(lb1['Entries']) == 1 and not lb1['HasMore'], str(lb1)[:200])
    st, _, lb2 = svc('KntLeaderboardService', 'GetLeaderboards', dict(lbq, page=2))
    check('leaderboard past the end is empty', st == 200 and lb2['Entries'] == [] and not lb2['HasMore'], str(lb2)[:200])
    ranks = [e['Rank'] for e in lb['Entries'] + lb1['Entries']]
    check('ranks run 1..11', ranks == list(range(1, 12)), ranks)
    others = [e['ProfileId'] for e in lb['Entries'] + lb1['Entries'] if e['ProfileId'] != profile]
    st, _, rp2 = svc('SharedProfileService', 'ResolveProfiles', {'profileIDs': others})
    check('stand-ins resolve as PSN players (no [steam] tag)', st == 200 and len(rp2) == len(others) and all(
        p['LinkedAccounts'].get('ps4') and p['LinkedAccounts'].get('ps4onlineid') == p['Gamertag'] for p in rp2), rp2)
    check('stand-in account ids are stable', rp2 == svc('SharedProfileService', 'ResolveProfiles', {'profileIDs': others})[2])
    st, _, gt = svc('SharedProfileService', 'ResolveGamerTags', {'profileIds': others})
    check('ResolveGamerTags has no Steam names', st == 200 and gt['steam'] == {} and len(gt['ps4']) == len(others), gt)
    st, _, flb = svc('KntLeaderboardService', 'GetFriendLeaderboards', dict(lbq, page=0))
    check('friend leaderboard has the player', st == 200 and (flb.get('CurrentPlayer') or {}).get('Score') == 50000, str(flb)[:200])

    # --- every TacSim mode: each mission loads, has its challenges, and can be finished
    lists = {l['Name']: l['Missions'] for l in menu['MissionLists']}
    by_id = {m['id']: m for m in menu['Missions']}
    for mode in ('KNT_Escalations', 'KNT_Operations', 'KNT_Activities'):
        ids = []
        for e in lists.get(mode, []):
            mid = e if isinstance(e, str) else e.get('id')
            ids += (by_id[mid].get('Group') or {}).get('Children') or [mid]
        check(f'{mode} has missions', len(ids) > 0, mode)
        for mid in ids:
            m = by_id.get(mid)
            if not m:
                check(f'{mode} {mid} in menu content', False)
                continue
            st, _, g = svc('KntSessionService', 'GetForPlay', {'missionId': mid})
            ok = st == 200 and g['Static']['Mission']['id'] == mid and g['Dynamic'].get('NewSessionId')
            check(f'{mode} GetForPlay {mid}', ok and g['Static']['Mission']['Gameplay']['Checkpoint'], (st, str(g)[:200]))
            own = [t for t in m['Gameplay']['Tags'] if t != 'online_global']
            st, _, mc = svc('KntProgressionService', 'GetChallenges', {'query': '|'.join(m['Gameplay']['Tags'])})
            check(f'{mode} challenges {mid}', st == 200 and any(set(own) & set(c['KntDefinition']['Tags']) for c in mc),
                  (st, own))
            if ok:
                st, _, s = svc('KntSessionService', 'StopSession', {'sessionId': g['Dynamic']['NewSessionId'], 'gameTime': 100,
                                                                    'score': 1000, 'scoreDetails': {'Time': 500, 'Precision': 300, 'Flair': 200}})
                check(f'{mode} StopSession {mid}', st == 200 and s.get('MissionId') == mid, (st, str(s)[:200]))

    # --- calls that only hand data to the server
    st, _, _ = svc('DefaultLoadoutService', 'Set', {'location': 'TSIM', 'loadout': {}})
    check('DefaultLoadoutService/Set accepted', st == 204, st)
    st, _, _ = svc('FeedbackService', 'AddFeedback', {'missionId': tiers[0], 'rating': 1})
    check('FeedbackService/AddFeedback accepted', st == 204, st)

    # --- challenges
    cid = ch[0]['Definition']['Id']
    st, _, cc = svc('KntSessionService', 'CompleteActiveChallenge', {'challengeId': cid})
    check('CompleteActiveChallenge', st == 200 and cid in (cc.get('CompletedChallengeIds') or []), (st, cc))
    st, _, ccc = svc('KntSessionService', 'CompleteCachedChallenges', {'challengeIds': [ch[1]['Definition']['Id']]})
    check('CompleteCachedChallenges', st == 200, (st, ccc))

    # --- Intel shop: buy the cheapest item the player can afford
    st, _, unl = svc('KntInventoryService', 'GetUnlockables')
    lvl = svc('KntProfileService', 'GetPlayerProgression')[2]['PlayerProgression']['Level']
    shop = [u for u in unl if u.get('IntelShop') and u.get('CanBuy') and u.get('PriceValue', 0) > 0
            and u.get('RequiredLevel', 0) <= lvl]
    if shop:
        item = min(shop, key=lambda u: u['PriceValue'])
        iid = item['UnlockableState']['Id']
        st, _, buy = svc('KntInventoryService', 'AcquireUnlockable', {'unlockableId': iid, 'priceAmount': item['PriceValue']})
        check('AcquireUnlockable', st == 200, (st, buy))
        st, _, inv2 = svc('KntInventoryService', 'GetInventory')
        check('bought item in inventory', iid in json.dumps(inv2), iid)
        st, _, unl2 = svc('KntInventoryService', 'GetUnlockables')
        owned = next(u for u in unl2 if u['UnlockableState']['Id'] == iid)
        check('bought item marked owned', owned['UnlockableState']['State'] != 0, owned['UnlockableState'])
    else:
        check('an affordable Intel shop item exists', False, [(u['UnlockableState']['Id'], u.get('PriceValue'), u.get('RequiredLevel'), u.get('CanBuy')) for u in unl if u.get('IntelShop')][:5])

    # --- token refresh
    st, _, ref = req('POST', '/oauth/token', 'grant_type=refresh_token&refresh_token=' + tok['refresh_token'])
    check('refresh_token grant', st == 200 and ref.get('access_token'), (st, ref))
    st, _, init2 = req('GET', '/authentication/api/configuration/Init?configName=ps4-prod')
    check('same profile after refresh', st == 200 and init2['profileid'] == profile, init2)
    st, _, _ = req('GET', '/healthz')
    check('proxy healthz', st == 200)

    if LOCAL:
        old_client()

LATER_TAGS = {'magnolia_jewelbeetle', 'rose_tigerbeetle'}  # added in game 1.3.0

def old_client():
    """PS5 01.018.000 is game 1.1.1: what 1.3.0 added (Safe House, the Rose Tigerbeetle activities and
    their challenges) has no text or art there, so the backend leaves it out for that client."""
    with open(os.path.join(DATA, 'menucontent.json')) as f:
        full = json.load(f)
    later = {m['id'] for m in full['Missions'] if LATER_TAGS & set(m['Gameplay'].get('Tags') or [])}
    check('content has 5 missions from 1.3.0', len(later) == 5, len(later))
    form = ('grant_type=external_psn&psn_userid=1111111111111111111&pId=&authcode=bond-ps5-local-2'
            '&psn_issuerid=256&psn_onlineid=OldBuild018&fsp=false&product_id=EP3969-PPSA11386_00-007FIRSTLIGHT000'
            '&psn_cid=&buildid=1&locale=en&rgn=eu&gs=ps4-prod_1')
    st, _, tok = req('POST', '/oauth/token', form)
    check('1.1.1 client login', st == 200, st)
    auth = {'Authorization': 'bearer ' + tok['access_token']}
    def osvc(method, body=None, service='KntAggregateService'):
        return req('POST', f'/services/{service}/{method}', body if body is not None else {}, auth)
    # a client that never sent its version still gets everything
    st, _, menu = osvc('GetMenuContent')
    check('no version yet: all missions', st == 200 and len(menu['Missions']) == 71, len(menu.get('Missions', [])))
    st, _, _ = osvc('GetBlobOfflineCacheDatabaseDiff', {'productVersion': '1, 1, 1, 0'}, 'AuthenticationService')
    check('1.1.1 offline cache diff', st == 200, st)
    st, _, menu = osvc('GetMenuContent')
    ids = {m['id'] for m in menu['Missions']}
    check('1.1.1: 1.3.0 missions left out', st == 200 and len(menu['Missions']) == 66 and not ids & later, len(ids))
    lists = {l['Name']: l['Missions'] for l in menu['MissionLists']}
    check('1.1.1: no list names a left-out mission', not any(set(v) & later for v in lists.values()))
    check('1.1.1: operations are Clean Infiltration and The Garden Party', len(lists.get('KNT_Operations', [])) == 2,
          lists.get('KNT_Operations'))
    check('1.1.1: activities list kept, empty', lists.get('KNT_Activities') == [], lists.get('KNT_Activities'))
    st, _, ch = osvc('GetChallenges', {'query': 'all'}, 'KntProgressionService')
    tags = [set(c['KntDefinition']['Tags']) for c in ch]
    check('1.1.1: 15 challenges left out', st == 200 and len(ch) == 322 and not any(t & LATER_TAGS for t in tags), len(ch))
    st, _, q = osvc('GetChallenges', {'query': 'magnolia_jewelbeetle|rose_tigerbeetle'}, 'KntProgressionService')
    check('1.1.1: tag query finds none of them', st == 200 and q is None, (st, str(q)[:200]))
    st, _, q = osvc('GetChallenges', {'query': 'rose_firefly'}, 'KntProgressionService')
    check('1.1.1: other tags still answer', st == 200 and len(q or []) == 8, len(q or []))
    profile = req('GET', '/authentication/api/configuration/Init?configName=ps4-prod', headers=auth)[2]['profileid']
    for mid in sorted(later):
        st, _, mo = osvc('GetChallengeMosaic', {'missionId': mid, 'profileId': profile}, 'KntProgressionService')
        bad = [c for c in (mo or {}).get('Challenges', []) if LATER_TAGS & set(c['KntDefinition']['Tags'])]
        check(f'1.1.1: mosaic of {mid[:8]} has none of them', st == 200 and not bad, (st, len(bad)))
    # an updated game (1.3.x) gets them back
    st, _, _ = osvc('GetBlobOfflineCacheDatabaseDiff', {'productVersion': '1, 3, 1, 0'}, 'AuthenticationService')
    st, _, menu = osvc('GetMenuContent')
    check('1.3.1 again: all missions', st == 200 and len(menu['Missions']) == 71, len(menu.get('Missions', [])))

main()
