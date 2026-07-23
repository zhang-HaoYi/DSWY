import sqlite3, json, datetime

DB = r"C:\Users\QQ302\.local\share\mimocode\mimocode.db"
conn = sqlite3.connect(DB)
c = conn.cursor()

# Check actual message data format for a few sessions
sample_sessions = [
    "ses_0824a1e1affe81lM2qVFEbok9t",  # 拓展AI框架
    "ses_08543a983ffeUozW3cLQEvFd0T",  # 调试框架修复
    "ses_0869d95e1ffeSGvZstZHhChfLL",  # SSL支持
    "ses_0881e09f8fferBb4YIZpmQY2z1",  # ai-cli
    "ses_08f73c50dffeHhrVz25Nr0fQWF",  # docker_ipc
    "ses_09aa4bd4cffevZh19cdZd8xt3U",  # DX12全零
]

for sid in sample_sessions:
    c.execute("""SELECT m.id, json_extract(m.data, '$.role') as role, m.data
                 FROM message m
                 WHERE m.session_id = ? AND json_extract(m.data, '$.role') = 'user'
                 ORDER BY m.time_created LIMIT 3""", (sid,))
    rows = c.fetchall()
    print(f"\n=== {sid} ===")
    for mid, role, data_str in rows:
        d = json.loads(data_str)
        # Print all keys
        print(f"  Keys: {list(d.keys())}")
        # Try different content fields
        for key in ['content', 'message', 'text', 'input']:
            if key in d:
                val = d[key]
                if isinstance(val, str):
                    print(f"  {key} (str): {val[:200]}")
                elif isinstance(val, list):
                    print(f"  {key} (list): {json.dumps(val, ensure_ascii=False)[:300]}")
                else:
                    print(f"  {key} ({type(val).__name__}): {str(val)[:200]}")
        # Also check parts field
        if 'parts' in d:
            print(f"  parts: {json.dumps(d['parts'], ensure_ascii=False)[:300]}")
        # Print raw data truncated
        print(f"  RAW: {data_str[:400]}")
        print()

conn.close()
