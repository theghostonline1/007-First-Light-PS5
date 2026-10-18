#!/usr/bin/env python3
"""Moves your progress from the 0.2.0 computer backend to the PS5.

The computer backend kept everything in userdata/octopussy.db. This writes the same profiles in the
format bond-server keeps on the console (/data/bond-server/profiles.json). Copy the file it writes
to the PS5 while bond-server is not running (or reload bond-server right after).

usage: python3 import_backend.py <path to octopussy.db> [profiles.json]
"""
import json, sqlite3, sys


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    db = sqlite3.connect(sys.argv[1])
    out_path = sys.argv[2] if len(sys.argv) > 2 else "profiles.json"
    q = lambda sql, *a: db.execute(sql, a).fetchall()

    users = {}
    for ext, uid, xp, level, intel, sess, mission, gamertag in q(
            "SELECT steam_id, uuid, xp, level, intel, active_session_id, active_mission_id, gamertag FROM knt_users"):
        u = {"external": ext or "", "gamertag": gamertag or "", "xp": xp or 0, "level": level or 1, "intel": intel or 0,
             "session": sess or "", "mission": mission or "", "custom": {}, "inventory": [], "unlockables": {},
             "challenges": {}, "rewarded": {}, "missions": [], "scores": {}}
        for item, amount, typ, new in q("SELECT item_id, amount, type, is_new FROM knt_user_inventory_items WHERE uuid = ? ORDER BY id", uid):
            u["inventory"].append({"Id": item, "Amount": amount, "Type": typ or "", "IsNew": bool(new)})
        for item, state in q("SELECT unlockable_id, state FROM knt_user_unlockables WHERE uuid = ?", uid):
            u["unlockables"][item] = state
        for cid, cs, pc, pm, newly in q("SELECT challenge_id, completion_state, progress_current, progress_max, newly_completed "
                                        "FROM knt_user_challenges WHERE uuid = ?", uid):
            num = lambda v: int(v) if float(v).is_integer() else v
            u["challenges"][cid] = [cs, num(pc), num(pm), bool(newly)]
        for (cid,) in q("SELECT challenge_id FROM knt_user_rewarded_challenges WHERE uuid = ?", uid):
            u["rewarded"][cid] = True
        for mid, pid, done, when, nxt in q("SELECT mission_id, progression_id, completed, completion_time, next_mission_id "
                                           "FROM knt_user_mission_progressions WHERE uuid = ? ORDER BY rowid", uid):
            u["missions"].append({"m": mid, "id": pid, "c": bool(done), "t": when, "n": nxt or None})
        for mid, score, t, p, f in q("SELECT mission_id, score, time, precision, flair FROM knt_user_mission_scores "
                                     "WHERE uuid = ? ORDER BY mission_id, score DESC, id ASC", uid):
            lst = u["scores"].setdefault(mid, [])
            if len(lst) < 10:
                lst.append({"Score": score, "Time": t, "Precision": p, "Flair": f})
        try:
            for key, data in q("SELECT key, data FROM custom_profile_data WHERE user_id = ?", uid):
                u["custom"][key] = data
        except sqlite3.OperationalError:
            pass  # older databases had no custom profile table
        users[uid] = u

    if not users:
        sys.exit("no profiles in that database")
    last = max(users, key=lambda k: users[k]["xp"])
    with open(out_path, "w") as f:
        json.dump({"last": last, "users": users}, f, separators=(",", ":"))
    for uid, u in users.items():
        print(f"{u['gamertag'] or uid}: level {u['level']}, {u['xp']} XP, {u['intel']} Intel, "
              f"{len(u['inventory'])} items, {len(u['missions'])} missions")
    print(f"wrote {out_path}. Copy it to the PS5 as /data/bond-server/profiles.json")


if __name__ == "__main__":
    main()
