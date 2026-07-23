import sqlite3, json, datetime

DB = r"C:\Users\QQ302\.local\share\mimocode\mimocode.db"
conn = sqlite3.connect(DB)
c = conn.cursor()

def ts_to_str(ts):
    if ts is None: return "N/A"
    try:
        return datetime.datetime.fromtimestamp(ts/1000).strftime("%Y-%m-%d %H:%M:%S")
    except:
        return str(ts)

# Query parts for user messages in key sessions
key_sessions = [
    "ses_0824a1e1affe81lM2qVFEbok9t",  # 拓展AI框架支持YOLOv8多后端训练 (fork #2)
    "ses_08543a983ffeUozW3cLQEvFd0T",  # 调试框架修复
    "ses_0869d95e1ffeSGvZstZHhChfLL",  # SSL支持
    "ses_0881e09f8fferBb4YIZpmQY2z1",  # ai-cli
    "ses_08f73c50dffeHhrVz25Nr0fQWF",  # docker_ipc
    "ses_09aa4bd4cffevZh19cdZd8xt3U",  # DX12全零
    "ses_085c7b3d1ffereQgKypDkjDqdY",  # AI网络框架重构
]

for sid in key_sessions:
    c.execute("""SELECT p.id, p.message_id, p.time_created, p.data
                 FROM part p
                 JOIN message m ON p.message_id = m.id
                 WHERE m.session_id = ?
                   AND json_extract(m.data, '$.role') = 'user'
                 ORDER BY p.time_created""", (sid,))
    parts = c.fetchall()
    
    c.execute("""SELECT title FROM session WHERE id = ?""", (sid,))
    title_row = c.fetchone()
    title_str = title_row[0] if title_row else "Unknown"
    
    print(f"\n{'='*80}")
    print(f"SESSION: {sid} | {title_str}")
    print(f"{'='*80}")
    
    for pid, mid, tc, data_str in parts:
        d = json.loads(data_str)
        ptype = d.get('type', 'unknown')
        if ptype == 'text':
            text = d.get('text', '')
            if text.strip():
                if len(text) > 400:
                    text = text[:400] + "..."
                print(f"  USER TEXT @ {ts_to_str(tc)}: {text}")
        elif ptype == 'tool':
            tool = d.get('tool', 'unknown')
            state = d.get('state', {})
            inp = state.get('input', {})
            # Show tool call summary
            if isinstance(inp, dict):
                cmd = inp.get('command', inp.get('cmd', ''))
                if cmd:
                    print(f"  USER TOOL @ {ts_to_str(tc)}: {tool} -> {str(cmd)[:200]}")
            elif isinstance(inp, str):
                print(f"  USER TOOL @ {ts_to_str(tc)}: {tool} -> {inp[:200]}")
        elif ptype == 'checkpoint':
            print(f"  CHECKPOINT @ {ts_to_str(tc)}")
        else:
            print(f"  PART({ptype}) @ {ts_to_str(tc)}")

conn.close()
