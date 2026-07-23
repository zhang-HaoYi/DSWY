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

# Key non-checkpoint sessions for this project (My_lib), recent ones
key_sessions = [
    "ses_0824a1e1affe81lM2qVFEbok9t",  # 拓展AI框架支持YOLOv8多后端训练 (fork #2)
    "ses_0827af9eeffeIOzl23tRdAH2qz",  # 构建 test_yolov8 并排查错误
    "ses_0852781aaffet3gURC4up0iq7U",  # 拓展AI框架支持YOLOv8多后端训练 (fork #1)
    "ses_08543a983ffeUozW3cLQEvFd0T",  # 调试框架修复test_yolov8.cpp崩溃
    "ses_08580e2e5ffeFs0zwNpmmyxWtw",  # 拓展AI框架支持YOLOv8多后端训练
    "ses_085c7b3d1ffereQgKypDkjDqdY",  # AI网络框架重构与多后端YOLOv8训练对比
    "ses_0869d95e1ffeSGvZstZHhChfLL",  # 为网络模块添加SSL支持实现HTTPS下载
    "ses_08793c087ffeBWpzlKBHPZHVXA",  # 遵循rhiapi编写test_all_gpu_backward.cpp
    "ses_0881e09f8fferBb4YIZpmQY2z1",  # ai-cli 重新开题准备（docker-helper 延期）
    "ses_08a63caefffeMu9k5nZ4rR9L17",  # 重构docker-web.html为跨平台API架构
    "ses_08ac9f2baffeBB4wOh9jhqljB4",  # docker-helper Windows 编译无回归讨论
    "ses_08f73c50dffeHhrVz25Nr0fQWF",  # 解决docker_ipc.hpp导致的nlohmann/json依赖传播
    "ses_0912b8664ffepui7IQppCbAu7U",  # docker-helper 第1阶段开发
    "ses_09aa4bd4cffevZh19cdZd8xt3U",  # DX12 compute shader 全零输出调试
    "ses_0a1609c32ffe3veLgkP3z9n20c",  # CMake 构建错误：未找到 nlohmann_json
]

# Get user messages from each session to find rules/decisions/errors
for sid in key_sessions:
    c.execute("""SELECT m.id, m.agent_id, json_extract(m.data, '$.role') as role, 
                 m.time_created, m.data
                 FROM message m
                 WHERE m.session_id = ? AND json_extract(m.data, '$.role') = 'user'
                 ORDER BY m.time_created""", (sid,))
    user_msgs = c.fetchall()
    
    c.execute("""SELECT title FROM session WHERE id = ?""", (sid,))
    title = c.fetchone()
    title_str = title[0] if title else "Unknown"
    
    print(f"\n{'='*80}")
    print(f"SESSION: {sid} | {title_str}")
    print(f"{'='*80}")
    for mid, agent_id, role, tc, data in user_msgs:
        try:
            d = json.loads(data)
            content = d.get('content', '')
            if isinstance(content, list):
                text = ' '.join([p.get('text', '') for p in content if isinstance(p, dict)])
            else:
                text = str(content)
            # Truncate long messages
            if len(text) > 500:
                text = text[:500] + "..."
            print(f"  USER @ {ts_to_str(tc)}: {text}")
        except:
            print(f"  USER @ {ts_to_str(tc)}: [parse error]")

conn.close()
