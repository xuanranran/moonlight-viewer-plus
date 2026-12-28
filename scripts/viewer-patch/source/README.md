# Viewer+ 源码适配

当前基线为 [Moonlight V+ v6.6.2](https://github.com/qiin2333/moonlight-qt/releases/tag/v6.6.2)。[Viewer+ 提交 03f95a49](https://github.com/xuanranran/moonlight-viewer-plus/commit/03f95a49fd9c4afcaf9883172bf24ea2ddaef9f2) 对应的源码文件树 ID 为 `7ce94c9dee24b0ede79b8a6386f15e19fdf74d6c`。

## 用户只需要做什么

如果补丁管理器提示需要适配，请先导出 TXT 报告。提供这份报告即可。可选的 `Check-Update.cmd` 会根据已安装原版的版本号，从 GitHub 下载相应标签的源代码到本机专用目录，检查代码和语言文件的兼容性，生成另一份 JSON 报告。不发送本机配置，也不编译或执行新下载的源码。

这个额外检查需要 Git 和 Python 3.10 以上。默认检测 `C:\Program Files\Moonlight Game Streaming\Moonlight.exe`。可在 PowerShell 里用 `.\Check-Update.ps1 -Stock 'D:\Moonlight\Moonlight.exe'` 选择不同位置。

报告会保存在 `%LOCALAPPDATA%\Moonlight Viewer Plus\PatchReports`。如果发布标签还不存在或当前网络无法连接 GitHub，可以只使用管理器导出的 TXT。

| JSON 中的状态 | 下一步 |
| --- | --- |
| `applicable` | 补丁上下文匹配。仍须从目标版本重新编译和实测 |
| `conflict` | 查看 `conflicting_files` 中的代码或语言文件 |
| `review-modules` | 查看 `module_changes` 中的依赖。尤其要检查原生输入接口和传输层 |

## 使用已有本地仓库

以下示例从本文件所在目录运行。把 `$repo` 和 `$ref` 改为本地原版源码仓库和对应版本的 Git 引用。检查只读取已提交的源文件，不会把本地未提交改动混入结果。

```powershell
$repo = 'D:\src\moonlight-qt'
$ref = 'v6.6.2'
python -I .\adapt.py --repo $repo --ref $ref --report .\compatibility.json
```

工具会在临时 Git 索引中执行补丁预检。遇到冲突会提前停止，不会改写当前代码、客户端或配对设置。想准备独立的构建目录时，使用一个尚不存在的输出路径。

```powershell
python -I .\adapt.py --repo $repo --ref $ref --prepare D:\src\viewer-next --lrelease C:\Qt\6.12.1\msvc2022_64\bin\lrelease.exe
```

`ViewerPlus.code.patch` 只包含功能代码和便携构建脚本。语言合并器从 `translations.json` 读取简体及繁体条目，保留原有翻译并重新编译两份 Qt 语言包。遇到同一条目不同翻译时停止，避免静默覆盖。完整补丁 `ViewerPlus.full.patch` 还包含文档和已生成的语言包，仅用于精确基线。对上述基线使用 `--full --prepare D:\src\viewer-exact` 后，工具会核对完整文件树 ID。

## 适配版本的开发步骤

1. 核对上游标签、子模块地址、输入 API 和构建脚本。针对报告里变化的文件人工合并。特别留意 `InputStream.c` 是否新增发送入口，以及全屏、重连和结束会话的处理。
2. 在已审核的独立源码目录中，按目标版本的编译要求准备环境。6.6.2 使用 Qt 6.12.1 MSVC x64、VS 2022 和 Windows SDK。建议用不含空格的编译路径。
3. 构建时为 `CI_VERSION` 指定真实目标版本。下列示例仅用于 6.6.2。

```powershell
Set-Location D:\src\viewer-next
git submodule update --init --recursive
.\setup-deps.ps1 -Architecture x64
$env:CI_VERSION='6.6.2'
.\scripts\build-viewer.ps1 -QtDir C:\Qt\6.12.1\msvc2022_64
```

4. 复核语言切换、键鼠手柄隔离、恢复控制、窗口标题栏、重连、性能统计、全屏和网页控制。只有完成编译和验证后，才能将新版本列入二进制补丁的兼容范围。
5. 用匹配的原版程序和干净的增强版运行文件导出新差分。不要把运行过的 Viewer+ 文件夹、主机清单、配置文件或配对凭据放入补丁。

参考 [Git 应用补丁说明](https://git-scm.com/docs/git-apply) 和 [Windows 差分创建](https://learn.microsoft.com/en-us/windows/win32/devnotes/msdelta-createdeltab)、[差分应用](https://learn.microsoft.com/en-us/windows/win32/devnotes/msdelta-applydeltab)。
