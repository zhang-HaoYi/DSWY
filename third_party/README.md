# third_party

本目录收存本项目 vendored 的第三方二进制与头文件，供构建与部署直接使用。两份包均取自官方 NuGet 包，版本、二进制与许可证文件已逐一核对。

| 目录 | 版本 | 来源 URL | 内容摘要 | 许可证文件 | 部署用二进制 |
|---|---|---|---|---|---|
| `agility-1.621/` | 1.621（包 `Microsoft.Direct3D.D3D12` 1.621.0） | https://www.nuget.org/packages/Microsoft.Direct3D.D3D12/1.621.0 | D3D12 Agility SDK 1.621：`include/` 的 D3D12 头文件；`bin/x64/` 的运行时 DLL | `LICENSE.txt`（Microsoft DirectX 软件许可条款）、`LICENSE-CODE.txt`（MIT） | `bin/x64/D3D12Core.dll`、`bin/x64/d3d12SDKLayers.dll` |
| `dxc-1.10.2611.19/` | 1.10.2611.19（包 `Microsoft.Direct3D.DXC` 1.10.2611.19） | https://www.nuget.org/packages/Microsoft.Direct3D.DXC/1.10.2611.19 | DXC 1.10.2611.19：`include/` 的 dxcapi.h 等头文件（`dx/linalg.h` 取自 DirectXShaderCompiler tag v1.10.2611）；`bin/x64/` 的编译器与 DXIL 运行时 DLL | `LICENSE-LLVM.txt`（LLVM Release License，University of Illinois/NCSA Open Source License）、`LICENSE-MS.txt`（Microsoft DirectX Shader Compiler 微软软件许可条款）、`LICENCE-MIT.txt`（MIT）、`LICENCE-APACHE-LLVM.txt`（Apache-2.0 WITH LLVM-exception，覆盖 `include/dx/linalg.h`） | `bin/x64/dxcompiler.dll`、`bin/x64/dxil.dll` |

## 来源与校验

- Agility 1.621 来自 NuGet 官方包 `microsoft.direct3d.d3d12.1.621.0.nupkg`，包内 `build/native/bin/x64/D3D12Core.dll`、`d3d12SDKLayers.dll` 与 `build/native/include` 下的头文件为本目录内容；部署用 DLL 的 SHA-256 与包内文件一致（D3D12Core.dll：`156098A8827828F378FC62D1A148B44CD062429E7DEC14F109540F7B5B2048DF`）。
- DXC 1.10.2611.19 来自 NuGet 官方包 `microsoft.direct3d.dxc.1.10.2611.19.nupkg`，包内 `LICENCE-MIT.txt`、`LICENSE-LLVM.txt`、`LICENSE-MS.txt` 与本目录同名文件 SHA-256 一致；部署用 DLL 的 SHA-256 与包内文件一致（dxcompiler.dll：`518CCA724267F5D89E1AB5610B70CDCB29311ED65BB9F20CE956F451E7245238`）。本目录的 `LICENCE-APACHE-LLVM.txt` 原样取自同一下载的 NuGet 包内 `build/native/include/hlsl/LICENCE.txt`（222 行，Apache License 2.0 with LLVM Exceptions，覆盖 HLSL Standard Header），与该包内条目 SHA-256 一致（`F47B94FC51B04F4354A6C6F41FB84B0BD22A8EBFCDE9F93C1B4D9ABD7F6D14C2`）；该缓存 nupkg 的 SHA-256 为 `DF55C8830E00DBDA9B43331BC9FDED0C48F9429F5CA1A5349D8B5AAC4BB22A9D`。
- 两个 NuGet 包内均未提供 `ThirdPartyNotices.txt`。
- 仓库只收存上表列出的头文件与 DLL，**不含 `dxc.exe`**；T16 的 `cs_6_10` + `dx/linalg.h` 手工编译验证使用从官方 DXC NuGet 包临时提取的 `dxc.exe`（编译后不保留）。

## 许可证边界

本目录收存的第三方代码与二进制保留各自许可证，不受仓库根 [LICENSE](../LICENSE)（MITNC-1.0）重新许可；根许可证仅适用于本项目自身代码与文档。使用、分发本目录内容时，须遵守各包目录内附带的许可证文件。

- Agility 1.621 来自 NuGet 包 `Microsoft.Direct3D.D3D12` 1.621.0：`LICENSE.txt` 为 Microsoft DirectX 微软软件许可条款；`LICENSE-CODE.txt` 为 MIT。
- DXC 1.10.2611.19 来自 NuGet 包 `Microsoft.Direct3D.DXC` 1.10.2611.19，对应 DirectXShaderCompiler 版本 1.10.2611.19（tag `v1.10.2611`）：`LICENSE-LLVM.txt` 为 LLVM Release License（University of Illinois/NCSA Open Source License）；`LICENSE-MS.txt` 为 Microsoft DirectX Shader Compiler 微软软件许可条款；`LICENCE-MIT.txt` 为 MIT；`LICENCE-APACHE-LLVM.txt` 为 Apache-2.0 WITH LLVM-exception 全文，覆盖 `include/dx/linalg.h` 头部声明的该许可证。
