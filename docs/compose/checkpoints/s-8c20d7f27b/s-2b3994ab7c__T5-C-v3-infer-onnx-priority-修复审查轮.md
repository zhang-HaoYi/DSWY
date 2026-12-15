# T5-C-v3-infer-onnx-priority-修复审查轮

生成时间：2026-12-13T03:47:03.949Z
> 会话：s-2b3994ab7c

## 本轮目标
只读复核修复轮四件事是否闭环（死 include / demo.md §16 三处不精确 / 旧模型 ONNX ERROR 噪音 / 自产产物未加载的证据边界），独立重编 model 并独立复跑判定矩阵与噪音计数，核对修复轮足迹是否越界、是否引出新问题。

## 变更文件
- 只读复核：未修改任何源码/手册/测试/CMake（全仓 11:30 后仅修复轮那 6 个文件有 mtime，均为 11:39:58-11:42:26，本审查 11:43-11:50 段 0 个源文件变动）
- build\t5c_fixqr_evidence\REVIEW.md（新增）：本轮独立复核证据小结
- build\t5c_fixqr_evidence\rebuild_full.log（复制构建输出）、office.log、old.log、nofb.log、onnx_meta.log（独立复跑与元数据）
- 构建产物：删除 model.dir 下 6 个 .obj（五源 + v3_entry_decision）与 model.exe 后强制重编，exe 6296064 B / 11:44:19
- 临时判定目录 build\bin\Release\model\res\models\t5c-fixqr-noffb（合成无配置资产）用后已删除，--list 复核仅剩 3 个真实模型

## 关键决策
- 四问全通过；修复轮自述的数值与证据可独立复现（含重编、判定矩阵、噪音计数、元数据、grep 命中数）
- 重编方式采用「删 6 个 obj + 删 exe 再 build」以证明真正重编译而非复用增量，未删除任何源码或缓存目录以外内容
- 本机无 rg，grep 口径判定为「模式与命中数成立、命令工具名依赖环境」，记为非阻塞注记
- 合成无配置资产只在 build/bin/Release/model/res/models 下建临时目录，用后即删，--list 复核仅剩 3 个真实模型

## 验证方式与结果
R1 通过：五文件对 ultralytics_recognizer/onnx_network_config 命中 0/0/0/0/0；删 6 个 obj 后独立重编 model 成功（编译+链接，exe 6296064 B/11:44:19，告警仅 C4244×158（全部出自 MSVC xutility 模板实例化，项目路径警告 0）+LNK4075，error 0）⇒ 无 transitive 依赖缺口；inference_v1v2.cpp:65-66 两条 include 仍在、mtime 12-12 15:04:31 未动。R2 通过：a) 脚注改为「已实测触发」（demo.md:706），全篇「静态核对/无法触发」0 命中；b) office 标外部 PyTorch 2.9.1/opset 12/262 节点全标准域/producer=pytorch/非 v3 自产件，office-old 标 producer=mylib_neural_network/37 节点全 mylib 域/254 init/两者不同类；onnx 1.23.2 独立读得 office(pytorch,2.9.1,opset12,nodes 262,init 127,domains{''=262})、old(mylib_neural_network,opset 13+mylib1,nodes 37,init 254,domains{mylib=37})，逐项相符；c) `存在 ⇒ JSON 旧版兼容路径` 全树 2 命中（v3_entry_decision.cpp:49、.h:15）、has_legacy_cfg 0 命中，与文档「2 命中属新语义/旧判定分支 0 处」一致（本机 PATH 无 rg，用等价 Select-String 字面复现，仅工具名不可字面执行）；d) 能力边界段写明依赖内置规则对 Ultralytics 形态展开、非该形态确定性失败 V3C1021（demo.md:689）。R3 通过：old 复跑 ONNX/回退相关 ERROR=0、WARN=1（基线 old_both.log 为 2×ERR+1×WAR）；该 WARN 同时含 V3C1021 与「未识别首项: op_0 (conv2d)」，其余未识别节点降 INFO ⇒ 诊断未丢；行为与优先级未变（入口判定 onnx、回退后 入口=json 旧版兼容、operators=37 connections=42、plan_hash=994217e5d4df800d、JSON 校验和 0x16395558381906335156、submitted=3 completed=3、exit 0）；office 仍 ONNX 主路径 262/262/0、IR nodes=37、plan_hash 同值、校验和 0x12695833469466058055(3/3)；合成无配置目录仍 3×ERROR（lowering/未识别/无可回退）+ return false 且无结果。R4 通过：demo.md 对 office 无「v3 自产/通用标准 ONNX 支持」残留（自产/外部/通用 逐条复查，仅 §16 批判式出现；§4.1 L185「标准 ONNX 直接 lowering」是流程标注，非支持面声明）。边界：11:30 后仅 6 文件变动，v3 库(include/src) 0、inference_v1v2.cpp/command_parser/v3_entry_decision/CMake 均未动；对 pre 快照 numstat 24/11 + 4×0/3 + 21/6 与修复轮自述一致；逐行 diff 显示只有日志行与 include 删除，无新错误码/新宏、未改优先级与 CLI exit code。

## 未完成项
- v3 自产 save_onnx 产物（<name>.onnx + class_name.txt，无 _config.json）经 examples/model v3 推理入口端到端加载仍无实证（office=外部 PyTorch 导出、old=自定义域旧图，均不可替代）——T6
- CLI 未回传 v3 推理失败（失败用例 exit 0）；缺目录名被 command_parser 前置守卫拦截 → 均属既有挂账，修复轮与本审查均未动
- demo.md 的 rg 复核命令在本机不可字面执行（无 ripgrep）

## 遗留风险
- 降噪把「失败 + config 存在」全部降为单行 WARN：若将来 v3 新产物旁残留一个旧 _config.json，真实 lowering 故障也会以 WARN 出现（前缀会是「ONNX lowering 失败」而非「属预期」，仍不静默，但严重级别降低）
- legacy_domain 前缀靠 r.message() 含「自定义算子域」子串判定，属消息文本耦合；库侧改文案会导致前缀回落到通用表述（不影响回退与诊断内容）
- demo.md 的 grep 复核命令写作 rg，但本机 PATH 无 rg；后续复现需换等价工具，字面执行会失败（命中数本身已核实为 2/0）

## 下一步建议
T5-C 四件事闭环，可交回父会话走质量轮复验并收尾：① demo.md §16 与代码/读数同轮一致（§16 F1-F4 自查段已在册）；② 剩余挂账不由本轮处理——CLI 推理失败仍 exit 0、不存在目录名被 command_parser 前置守卫拦截(exit 2)、v3 自产 save_onnx 产物经本 demo 端到端加载属 T6；③ 若父会话要收紧严重级别语义，建议单开一条「失败+config 存在」的 ERROR/WARN 分级规则（本轮不动）。
