import sqlite3, json, sys, datetime

DB = r"C:\Users\QQ302\.local\share\mimocode\mimocode.db"
conn = sqlite3.connect(DB)
c = conn.cursor()

# Convert unix timestamp to readable date
def ts_to_str(ts):
    if ts is None: return "N/A"
    try:
        return datetime.datetime.fromtimestamp(ts).strftime("%Y-%m-%d %H:%M:%S")
    except:
        return str(ts)

# List recent sessions (since 2026-07-15)
print("=== RECENT SESSIONS (since 2026-07-15) ===")
c.execute("""SELECT id, directory, title, time_created, time_updated, project_id 
             FROM session WHERE time_created >= 1752537600 
             ORDER BY time_created DESC""")
# 1752537600 is approximately 2025-07-15, let me compute properly
# 2026-07-15 00:00:00 UTC = ?
import time
target_ts = int(datetime.datetime(2026, 7, 15, 0, 0, 0).timestamp())
print(f"Target timestamp: {target_ts}")
c.execute("""SELECT id, directory, title, time_created, time_updated, project_id 
             FROM session WHERE time_created >= ? 
             ORDER BY time_created DESC""", (target_ts,))
for r in c.fetchall():
    sid, dir_, title, tc, tu, pid = r
    print(f"  {sid[:30]}... | {ts_to_str(tc)} -> {ts_to_str(tu)} | {title[:80]}")

# Also check if there are any sessions for this project
print("\n=== THIS PROJECT'S SESSIONS ===")
project_id = "1a226afb-b0f9-4082-bee9-c289a5ec13fe"
c.execute("""SELECT id, directory, title, time_created, time_updated 
             FROM session WHERE project_id = ? 
             ORDER BY time_created DESC LIMIT 10""", (project_id,))
for r in c.fetchall():
    sid, dir_, title, tc, tu = r
    print(f"  {sid[:30]}... | {ts_to_str(tc)} -> {ts_to_str(tu)} | {title[:80]}")

conn.close()
