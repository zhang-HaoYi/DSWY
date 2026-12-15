# T8-qa-质量轮

生成时间：2026-11-26T12:37:47.457Z
> 会话：s-3d2c2e8d2d

## 本轮目标
T8 stop控制八项实测+代码审查

## 变更文件
- 只读轮，无仓库变更（全部构建/测试/抓包脚本与运行副本在 %TEMP%/t8qa，webtest 台复用 %TEMP%/webtest 既有 27 项版）
- 发现 P1-1：local_control.cpp:306 pid_alive 判活逻辑反转（code != STILL_ACTIVE），Windows 下恒判死 → 有 .ctl 时 --stop 永远拒绝停机
- 发现 P1-2：main.cpp run_stop 对 http_client 用 req.set_url(相对路径)+send，库 build_full_url 未走（仅 http_client::post 等便捷方法走），serialize_head 的 url::parse 对相对路径 host.empty() 返回 false → 请求行 POST  HTTP/1.1 空 path → 服务端库层 make_404（http_server.cpp:352 纯文本，非网关兜底 HTML），GW_ADMIN_TOKEN 回退停机完全不可用且审计零记录
- 发现 P2-1：shutdown 成功路径无任何审计记录（全源 grep 无 admin.shutdown append；实测审计 JSONL 22 行 0 条 admin.shutdown），仅失败 401 记 admin.access/auth.check
- 发现 P3-1：main.cpp 注释笔误「会**会抛」（T8 新增行）

## 关键决策
- 总判定：未通过——两个 P1 使 --stop 主路径（控制文件轨）与回退路径（GW_ADMIN_TOKEN 轨）均不可用；但方案最关键风险点（置位时序）实测通过：curl 直发 POST 200 稳定到达（3/3），优雅退出链路（收到退出信号日志/退出码 0/.ctl 三处清理）全部落地
- A 面：/t:Rebuild 全量重编 gateway 0 错、网关源码 0 警告、argparse.hpp:471/:54 两条 C4101 库头（与预期一致）；mylib_parser 66 条 C4244 归属库自身非网关；gateway.vcxproj 恰 13 TU（12+local_control.cpp）
- B 面：C1 通过（git diff main.cpp 唯一删除行为注释行，run_launcher 未动，--stop 独立分支+矛盾报错）；C2 双轨落地（先台账 authenticate、失败且路径 /admin/shutdown 再比对 .ctl，sk_token_equal 常量时间，仅 shutdown 单点，身份 local_control）；C4 独占创建 CREATE_NEW/0600 O_EXCL 落地，令牌 35 字符独立于台账（实测不同）；C5 端口比对与 PID 探测代码存在但被 P1-1 击穿（PID 误判死→提前拒绝，端口不匹配分支实测不可达）；C6 失败侧 401 审计+掩码（sk-WR…aa/sk-H=…VG）实测通过，成功侧审计缺失=P2
- C 面八项实测：①.ctl 生成/内容/台账隔离 ✓ ②--stop 客户端收 200——用 curl 直发验证置位时序 ✓（exe --stop 本体被 P1-1/P1-2 拦截）③未持/错误令牌 401+审计 ✓ ④控制令牌 200 ✓ ⑤台账 admin 200 ✓ ⑥PID 死/端口不匹配报错不误杀 ✓（但 PID 死分支因 P1-1 对活进程也触发，属误报方向符合 C5 宁可误报死亡）⑦审计 admin.shutdown 成功记录缺失 ✗（P2）⑧回归冒烟 /health 200、/ 200、anon 401、user 6 字段恰 (name,entry,role,mount,takeover,callback)、admin 全量（+entry_present/auth/source_dir/admin_url）✓；webtest 27/27 PASS NODE_EXIT=0
- D 面：README §2.2/§2.3 与实测一致（格式四行 key=value）、§8.1 第 14 条存在且条数算式 14=1+5+8 成立、§10 #60/#61/#62 在案且编号连续、总数 62=待裁定13+已处置21(#13-#29,#59,#60-#62)+已修18+未覆盖10 算式自洽；README §3.3 表内「控制文件 PID 已死」与「端口不匹配」两行的实测行为因 P1-1 与文档描述不符（文档描述的是设计意图）
- 127.0.0.1 来源未伪造判定确认在案（auth.cpp:1314-1316 注释+README #61，实现轮自述与代码一致）

## 验证方式与结果
构建：/t:Rebuild gateway 0 错 0 网关警告（%TEMP%/t8qa_rebuild.log 533 行，argparse.hpp:471/:54 两条 C4101 唯一网关目标警告）；功能：%TEMP%/t8qa 独立副本（exe+web+插件+DLL），18401 端口，PowerShell TcpClient 原始请求探针 + 转发代理抓包（cap3.txt.0/.1 逐字节证据）；审计 JSONL 22 行逐行 ConvertFrom-Json 统计；webtest 27/27 NODE_EXIT=0；P/Invoke OpenProcess(0x00100000|0x00001000,14444)→code=259 佐证 P1-1；git status 181 行全程未变（只读轮承诺兑现，仓库文件零改动）

## 未完成项
- 实现者自述的「功能实测」八项中：--stop 端到端两条凭据轨均被 P1 阻断，需修复轮后复测
- webtest_fixed.mjs 未加 --stop/shutdown 断言（挂账 #10/#11 同类，维持）
- Linux/POSIX 分支未测（维持 #47 口径）

## 遗留风险
- P1-1 修复时注意 POSIX 分支 kill(pid,0) 语义正确（EPERM 判活），勿误改
- P1-2 修复时注意库 http_client::send 与便捷方法（post/get）的 URL 处理差异是库级语义（build_full_url 只在便捷方法内调用），plugin_proxy/health.cpp 等既有调用点用的是完整 URL 或便捷方法，需复核 run_stop 改法与库用法文档（07_api_http_client.md）一致
- P2-1 补审计的位置需防双重记录（dispatch 500/404 分支已有 admin.access 记录）
- 置位时序 200ms 遗留风险（send_response >200ms 打断响应）实测未触发，维持挂账即可
- README §3.3 两行行为描述在修复后需复核与实现一致
- mylib_parser 66 条 C4244 库警告在 /t:Rebuild 全量口径下暴露，属库侧遗留（非 T8 范围），与 argparse C4101 同类可挂账库侧

## 下一步建议
回报 lead：未通过，需修复轮。修复建议：①local_control.cpp:306 判活条件改为 code == STILL_ACTIVE（或 OpenProcess 失败即死+GetExitCodeProcess 后 code==STILL_ACTIVE 判活）；②run_stop 改用 client.post(\"/admin/shutdown\", ...) 或 set_url 前手工拼绝对 URL（或 req.host 填值）；③shutdown 成功路径补 audit_.append(...,\"admin.shutdown\",\"200\",...)（建议放 handle_admin dispatch 后按 resp.status_code 记，或 handler 内直记，local_control 身份 token 已置空掩码为 (none)）；④P3 注释笔误顺手修。修复后质量门重跑：--stop 端到端（ctl 轨+env 轨）、404 复现用例回归、审计 admin.shutdown 出现、其余八项复测。
