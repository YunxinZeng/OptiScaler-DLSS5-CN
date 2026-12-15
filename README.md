# OptiScaler DLSS 5 简体中文版

[![Windows x64](https://img.shields.io/badge/Windows-x64-2374ce)](https://github.com/YunxinZeng/OptiScaler-DLSS5-CN/releases/latest)
[![GitHub release](https://img.shields.io/github/v/release/YunxinZeng/OptiScaler-DLSS5-CN?color=168568)](https://github.com/YunxinZeng/OptiScaler-DLSS5-CN/releases/latest)
[![License](https://img.shields.io/badge/license-GPL--3.0-475569)](LICENSE)

**[下载 Windows 图形安装器](https://github.com/YunxinZeng/OptiScaler-DLSS5-CN/releases/latest/download/OptiScaler-CN-x64.exe)** · [DLL 与脚本包](https://github.com/YunxinZeng/OptiScaler-DLSS5-CN/releases/latest/download/OptiScaler-CN-DLL-x64.zip) · [使用反馈](https://github.com/YunxinZeng/OptiScaler-DLSS5-CN/issues)

在游戏内用中文调整神经渲染，在桌面选择游戏、查找模型、安装或卸载。基于 [Skynizz / OptiScaler-DLSS5 v1.3.0](https://github.com/Skynizz/OptiScaler-DLSS5/releases/tag/v1.3.0) 的社区汉化，保留上游的渲染算法、着色器和 GPU 调度。

![安装管理界面](docs/home.png)

## 从下载到打开面板

1. 退出游戏。下载上方 EXE，放到游戏目录之外运行。图形版无需另装 Python。请使用兼容的 NVIDIA RTX 显卡、近期驱动和 Windows x64 运行库。
2. 首次使用没有模型时，点击「从 RHI 下载」，核对来源后确认即可。程序会自动下载、解压并校验。已有模型可选「本机自动查找」或「选择 DLL」。
3. 在「安装管理」选择游戏实际运行的 EXE，点击「检测依赖」和「安装到游戏」。不要选择启动器。已有其他图形插件时先确认兼容性。请勿用于禁止加载第三方图形插件或启用反作弊的游戏。
4. 在游戏中使用 DirectX 12、启用 DLSS，按 **Insert** 打开 **DLSS 5** 面板。查看游戏目录的 `OptiScaler.log`，查找 `DLSS-NR running`。依赖检查通过只表示文件和接口检查成功。
5. 卸载前退出游戏并备份自定义 `OptiScaler.ini`。选择相同游戏后点「卸载」。不会移除原有模型或本机 RHI 缓存。

## 找不到 nvngx_dlssnr.dll？

| 文件 | 用途 | 来源 |
| --- | --- | --- |
| `OptiScaler.dll` | 汉化主库 | 本项目 EXE 和 DLL 包 |
| `nvngx.dll_dlssnr.dll` | 转发库 | 本项目 EXE 和 DLL 包 |
| `nvngx_dlssnr.dll` | NVIDIA 神经渲染模型 | 用户自行提供 |
| `nvngx_dlssd.dll` | 光线重建 | 不可替代神经渲染模型 |

优先使用你有权使用的游戏原始文件。也可在具备相应使用权时查看 [RHI 社区镜像的 310.9.16-nvidia 页面](https://github.com/RankFTW/rhi-repo/releases/tag/dlssnr-310.9.16-nvidia)。这是第三方镜像，项目与 NVIDIA、RHI 均无隶属关系。

选择「从 RHI 下载」并确认后，程序从上述社区项目下载 **nvngx_dlssnr_310.9.16-nvidia.zip**，自动验证并写入缓存。下载支持分段重试。完成后点击「下一步 · 安装管理」。如已下载 ZIP，点击「导入缓存」即可，无需手动解压。也可导入合法取得的原始 DLL。导入时校验 NVIDIA 数字签名、产品、版本与 DX12 导出，指定版本另核对 SHA-256。遇到签名错误请更换可信副本，不要改名替换。模型不随本项目发布。

- 本机缓存位于 `%LOCALAPPDATA%\RHI\DLSS-NR\310.9.16\nvngx_dlssnr.dll`
- 已验证的 DLL SHA-256 为 `2bc19bc09a7b89dd44f73e2ac0108fcc586e2154bdd0830f242f4f040e28789f`

![模型检测](docs/model.png)

## 更新与隐私

在「设置与更新」中点击「检测更新」，再选择下载位置。下载源限定到本仓库 GitHub 正式发行版，通过文件大小和 SHA-256 校验后保存，不自动执行。下载新版本后手动启动它，选择原游戏进行更新安装。程序没有遥测，记住游戏路径可关闭。Windows 签名校验可能访问证书服务。EXE 未使用商业代码签名证书，建议对照 Release 的 SHA256SUMS.txt。

![更新设置](docs/settings.png)

## 开发和验证

使用 Git 克隆项目。GitHub 自动生成的源码 ZIP 不包含子模块，构建脚本会从 Git 仓库取回锁定版本。需要 Windows x64、Git、Visual Studio 2022 C++ 工具链 v143、Windows SDK、Python 3.11 x64 和 PowerShell 7。建议使用短路径。

```powershell
git clone https://github.com/YunxinZeng/OptiScaler-DLSS5-CN.git
cd OptiScaler-DLSS5-CN
python -m pip install -r requirements.txt
./build.ps1
```

构建脚本在全新目录中将 `overlay/` 的界面文件覆盖到锁定的 [上游源码](https://github.com/Skynizz/OptiScaler-DLSS5/tree/fc702f8ca22f97b01bd6a02f3386bffb3484fc35)，分别编译主库与转发库，生成 `dist/OptiScaler-CN-x64.exe`。仅调试前端时，可将 DLL 包中的两个 DLL 和 OptiScaler.ini 放入 `payload/`，执行 `./build.ps1 -UseExistingPayload`。桌面代码在 `desktop/`，部署逻辑在 `deploy/`。

汉化主库已在 RTX 5090 Laptop GPU、621.40 驱动、《赛博朋克 2077》DX12、1920×1080 下与上游对照，日志记录神经渲染启动及第 2、3 遍创建。实际遍数另在 DX12 样例中文面板核对。测试中两版启动阶段均出现 Streamline 设备初始化错误，随后 NR 运行。未覆盖所有游戏、驱动与 Vulkan。反馈时请提供显卡、驱动、图形 API 和已隐去个人路径的错误片段，不要上传模型或存档。

## 致谢和许可

感谢 [Skynizz](https://github.com/Skynizz/OptiScaler-DLSS5)、[OptiScaler](https://github.com/optiscaler/OptiScaler)、[RHI](https://github.com/RankFTW/RHI) 和 [NeuralLinx](https://github.com/InfernalSyndicate/NeuralLinx)。修改包括简体中文界面、字体、布局、部署脚本和 Windows 前端。项目采用 [GPL v3](LICENSE)，第三方组件遵循[各自许可](Licenses)。商标归各自权利人所有。

**English** — Simplified Chinese UI and Windows installer for Skynizz OptiScaler-DLSS5. Includes local model discovery, NVIDIA signature checks, per-game deployment and manual GitHub updates. No proprietary NVIDIA model is bundled.
