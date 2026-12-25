# 从 MajdataPlay 内置目录迁移到 MajFFmpeg

本仓库（工作名 **MajFFmpeg**，来自 TeamMajdata/MajdataPlay issue #385）是 MajdataPlay FFmpeg 插件拆出后的独立仓库，供 MajdataPlay 和其他工程以 Git 子模块（或 UPM git 包）引用，做法与 MajRadar 相同。这是一次**本地演练**：尚未创建远端，下文的 `https://github.com/TeamMajdata/MajFFmpeg.git` 只是假定地址。

来源：MajdataPlay 分支 `refactor/ffmpeg-standalone` 的提交 `9d0ace3fe`（`dev` `6d25b0b2f` 之上的两个提交：`c7a98c48e` 去掉插件对游戏的依赖、`9d0ace3fe` 拆出录制程序集并让插件测试自给）。

## 历史

用 `git filter-repo` 在该分支的全新克隆上按下表路径提取并改名，保留了这些路径在 MajdataPlay 中的全部 38 个提交（作者、日期与提交说明不变，提交哈希因改写而不同）；提取结果逐个 blob 与 `9d0ace3fe` 的对应文件比对一致（861 个文件）。其后的提交只做本仓库根目录下的路径改写和新增文件。`#340` 之前由其他文件改名而来的少数 `.meta` 不跟随更早的历史。

```bash
git clone --no-local --no-checkout --single-branch -b refactor/ffmpeg-standalone <MajdataPlay> MajFFmpeg
cd MajFFmpeg
git filter-repo --force --paths-from-file paths.txt \
  --path-rename 'Tools/Tests/MajdataPlay.Tests/Plugins/FFmpeg/PlayMode/:Tests/PlayMode/' \
  --path-rename 'Tools/Tests/MajdataPlay.Tests/Plugins/FFmpeg/:Tests/EditMode/' \
  --path-rename 'Assets/Tests/EditMode/Plugins/FFmpeg/:Tests/EditMode/' \
  --path-rename 'Assets/Tests/EditMode/Plugins/FFmpeg.meta:Tests/EditMode.meta' \
  --path-rename 'Assets/Tests/PlayMode/Plugins/FFmpeg/:Tests/PlayMode/' \
  --path-rename 'Assets/Tests/PlayMode/Plugins/FFmpeg.meta:Tests/PlayMode.meta' \
  --path-rename 'Tools/Tests/Modules/FFmpegValidation/:Tools~/Tests/FFmpegValidation/' \
  --path-rename 'Tools/Tests/Modules/FFmpegArtifactValidation/:Tools~/Tests/FFmpegArtifactValidation/' \
  --path-rename 'Tools/Tests/Modules/FFmpegBuildValidation/:Tools~/Tests/FFmpegBuildValidation/' \
  --path-rename 'Tools/Tests/FFmpegValidation/:Tools~/Tests/FFmpegValidation/' \
  --path-rename 'Tools/Tests/FFmpegArtifactValidation/:Tools~/Tests/FFmpegArtifactValidation/' \
  --path-rename 'Tools/Tests/FFmpegBuildValidation/:Tools~/Tests/FFmpegBuildValidation/' \
  --path-rename 'Tools/FFmpeg/:Tools~/FFmpeg/' \
  --path-rename 'Assets/Plugins/MajdataPlay/FFmpeg/:'
git branch -m main
# filter-repo 保留了 MajdataPlay 的发布标签（2.1.0 … 2.1.4，指向改写后的提交）；它们是游戏版本，删除
git tag | xargs git tag -d
```

`paths.txt`（`Tools/Tests/FFmpeg*`、`Tools/Tests/MajdataPlay.Tests/Plugins/FFmpeg` 是这些目录的旧位置）：

```text
Assets/Plugins/MajdataPlay/FFmpeg/
Tools/FFmpeg/
Tools/Tests/Modules/FFmpegValidation/
Tools/Tests/Modules/FFmpegArtifactValidation/
Tools/Tests/Modules/FFmpegBuildValidation/
Tools/Tests/FFmpegValidation/
Tools/Tests/FFmpegArtifactValidation/
Tools/Tests/FFmpegBuildValidation/
Assets/Tests/EditMode/Plugins/FFmpeg/
Assets/Tests/EditMode/Plugins/FFmpeg.meta
Assets/Tests/PlayMode/Plugins/FFmpeg/
Assets/Tests/PlayMode/Plugins/FFmpeg.meta
Tools/Tests/MajdataPlay.Tests/Plugins/FFmpeg/
```

正式迁移时在合入 `dev` 后的提交上重跑同样的命令即可。

## 路径对照

| MajdataPlay | 本仓库 |
| --- | --- |
| `Assets/Plugins/MajdataPlay/FFmpeg/**`（`Runtime`、`Editor`、`Recording`、`Native`、`README.md`） | 仓库根目录 |
| `Assets/Plugins/MajdataPlay/FFmpeg.meta` | 不迁移，留在 MajdataPlay（子模块目录本身的 meta） |
| `Assets/Tests/EditMode/Plugins/FFmpeg/**`、`FFmpeg.meta` | `Tests/EditMode/**`、`Tests/EditMode.meta`（GUID 不变） |
| `Assets/Tests/PlayMode/Plugins/FFmpeg/**`、`FFmpeg.meta` | `Tests/PlayMode/**`、`Tests/PlayMode.meta`（GUID 不变） |
| `Tools/FFmpeg/**` | `Tools~/FFmpeg/**` |
| `Tools/Tests/Modules/FFmpegValidation/**` | `Tools~/Tests/FFmpegValidation/**` |
| `Tools/Tests/Modules/FFmpegArtifactValidation/**` | `Tools~/Tests/FFmpegArtifactValidation/**` |
| `Tools/Tests/Modules/FFmpegBuildValidation/**` | `Tools~/Tests/FFmpegBuildValidation/**` |
| `ThirdParty/FFmpeg.AutoGen`（子模块） | `ThirdParty~/FFmpeg.AutoGen`（子模块，同一提交 `51afb07`） |
| — | 新增：`package.json`、`LICENSE`（MajdataPlay 的 GPLv3 全文）、`MIGRATION.md`、`Tests.meta`（各带新 `.meta`）、`.gitattributes`、`.gitignore`、`.editorconfig`（MajdataPlay 的副本）、`.gitmodules` |

程序集名、命名空间、`.asmdef` 内容和所有已有 GUID 不变；场景和 Prefab 里的 `FFmpegVideoPlayer`、`FFmpegCameraCapturer` 引用不需要改。

## 布局

仓库根目录就是插件目录（与 MajRadar 一样把 `package.json` 放在根目录）。Unity 导入的只有插件、`AutoGen/`（FFmpeg.AutoGen 绑定）、`Native/` 和 `Tests/`；构建工具、验证程序和 FFmpeg.AutoGen 检出放在以 `~` 结尾的目录，Unity 不会把它们当作资源导入，也就不会为它们生成 `.meta`。`Tests/` 用 `UNITY_INCLUDE_TESTS` 约束，和在 MajdataPlay 时一样只在需要测试时编译。录制（`Recording/`）和各平台原生库（`Native/<平台>`）是独立目录，使用方可以用 sparse-checkout 排除（见 README「仓库结构与使用方式」）。不同于 MajRadar，本仓库提交全部 `.meta`：GUID 必须与 MajdataPlay 现有引用一致。

FFmpeg.AutoGen 与 `Native/` 的 ABI 绑定（FFmpeg 9.0.1）由本仓库的子模块 `ThirdParty~/FFmpeg.AutoGen` 固定：`Tools~/FFmpeg/ffmpeg.lock.json` 的 `bindingHeaders` 指向它的头文件，Unity 实际编译的绑定是 `AutoGen/Runtime`（程序集 `FFmpeg.AutoGen`），由 `Tools~/FFmpeg/sync-autogen.py` 从该子模块的 `Unity/` 目录原样拷贝，`--check` 校验二者一致；`FFmpegValidation.csproj` 和 `run-unity.ps1` 的隔离工程也用 `AutoGen/`。Unity 6000.3.17f1 不接受位于 `Assets/` 下的本地包（包括以 `~` 结尾的目录），所以宿主工程不能把清单指向这个子模块，绑定因此随插件一起作为普通资产提供。

## 本仓库内改写的路径（按文件）

- `Tools~/FFmpeg/build.py`：原生库输出 `Native`；绑定头缺失（子模块未初始化）时报错，而不是检查 0 个文件后继续。
- `Tools~/FFmpeg/verify-artifacts.py`：`Native`、`Tools~/FFmpeg/...`（锁文件、桥接源码、补丁、模拟器产物）。
- `Tools~/FFmpeg/ffmpeg.lock.json`：`bindingHeaders` → `ThirdParty~/FFmpeg.AutoGen/FFmpeg/include`（`Native/*/build-manifest.json` 中记录的旧路径是构建记录，未改；审计只比较 repository/tag/commit/abi）。
- `Tools~/Tests/FFmpegBuildValidation/*.py`、`Tools~/Tests/FFmpegArtifactValidation/test_verify_artifacts.py`：仓库根 `parents[4]` → `parents[3]`，`Tools~/FFmpeg/...`、`Native/Windows`。
- `Tools~/Tests/FFmpegValidation/FFmpegValidation.csproj`：插件与 AutoGen 源码 `../../../Runtime`、`../../../Recording/Runtime`、`../../../AutoGen/Runtime`；Unity 包程序集从属性 `UnityScriptAssemblies` 读取，默认是向上找到的 Unity 工程（含 `ProjectSettings/ProjectVersion.txt`）的 `Library/ScriptAssemblies`，找不到或缺少子模块时给出明确错误。
- `run-unity.ps1`：插件、`Native` 与 AutoGen 取自本仓库；游戏部分（Android Java 绑定及 Diagnostics、IO、ZString、PolySharp、Unsafe、`csc.rsp`、wrapper 生成器与 `Tools/AndroidJavaWrapper`、`AndroidMediaCodecEncoderQuery.cs`、`ProjectVersion.txt`）取自新参数 `-HostProject`（默认 `MAJDATAPLAY_ROOT`，再默认外层 Unity 工程）；Unity 版本校验改读 `package.json` 的 `unity` + `unityRelease`；默认媒体先读 `FFMPEG_TEST_MEDIA`，再用宿主的 `Assets/StreamingAssets/MaiCharts/Original/Zunda Overdance/bg.mp4`；相对 `-WorkDirectory` / `-Media` 相对本仓库根目录。
- `run-camera-editor.ps1`、`run-unity-importers.ps1`：仓库根改为 `../../..`，插件目录与 `Native/Windows`；后者的 `ProjectVersion.txt` 由 `package.json` 生成。
- `run-linux.sh`、`run-apple-native.sh`、`run-ios-native.sh`、`run-android-encoders.ps1`：仓库根、`Native/...`、`ThirdParty~/...`、`Tools~/...`；媒体不再默认取 MajdataPlay 的素材，改为参数或 `FFMPEG_TEST_MEDIA`（`run-ios-native.sh` 只在模拟器运行时需要）。
- `ValidateVulkanPlayerStartup.ps1`：用法示例路径。
- `Runtime/Interop/HardwareVideoPresenter.cs`：一条错误消息中的 `Tools/FFmpeg` → `Tools~/FFmpeg`；四个 `AssemblyInfo.cs` 与 `Tests/PlayMode/AssemblyInfo.cs` 的注释。
- 文档：`README.md`、`Tools~/FFmpeg/{README,CODEC-SUPPORT}.md`、`Tools~/FFmpeg/Native/README.md`、`Tools~/FFmpeg/patches/README.md`、三个验证目录的 README，按上表换算仓库内路径与相对链接；指向游戏的内容改写为「MajdataPlay 仓库的 …」，示例媒体写作 `<MajdataPlay>/Assets/StreamingAssets/...`。历史记录（`RESULTS.md`、`*-RESULTS.md`、`*-AUDIT-*.md`）同样换算并在开头注明。

## MajdataPlay 需要做的修改

以下在同一个提交内完成，否则两份插件的 GUID 与程序集名会冲突：

1. 删除 `Assets/Plugins/MajdataPlay/FFmpeg/` 下的全部内容（保留 `Assets/Plugins/MajdataPlay/FFmpeg.meta`）、`Assets/Tests/EditMode/Plugins/FFmpeg/` 与 `FFmpeg.meta`、`Assets/Tests/PlayMode/Plugins/FFmpeg/` 与 `FFmpeg.meta`、`Tools/FFmpeg/`、`Tools/Tests/Modules/FFmpegValidation/`、`FFmpegArtifactValidation/`、`FFmpegBuildValidation/`。
2. `git submodule add https://github.com/TeamMajdata/MajFFmpeg.git Assets/Plugins/MajdataPlay/FFmpeg`（`.gitmodules` 新增一项）。放在原路径时，`FFmpegGameValidation.csproj` 的 `../../../../Assets/Plugins/MajdataPlay/FFmpeg/Runtime` 等路径和所有文档里的插件路径都不用改。
3. FFmpeg.AutoGen：从 `Packages/manifest.json` 和 `packages-lock.json` 删除 `net.majdata.ffmpeg-autogen`，删除子模块 `ThirdParty/FFmpeg.AutoGen`，`FFmpegGameValidation.csproj` 的 AutoGen 源码路径改为 `Assets/Plugins/MajdataPlay/FFmpeg/AutoGen/Runtime`。绑定由 MajFFmpeg 的 `AutoGen/` 提供，程序集名仍是 `FFmpeg.AutoGen`。以下两种曾考虑的做法都不再适用：
   - 保留现有子模块 `ThirdParty/FFmpeg.AutoGen` 和清单 `file:../ThirdParty/FFmpeg.AutoGen/Unity`，但每次升级都要让它与 MajFFmpeg 的 `ThirdParty~/FFmpeg.AutoGen` 指向同一提交；或
   - 删除 `ThirdParty/FFmpeg.AutoGen` 子模块，`Packages/manifest.json` 改为 `"net.majdata.ffmpeg-autogen": "file:../Assets/Plugins/MajdataPlay/FFmpeg/ThirdParty~/FFmpeg.AutoGen/Unity"`（同时更新 `packages-lock.json`；**实测 Unity 6000.3.17f1 拒绝这个路径**），`FFmpegGameValidation.csproj` 的 `../../../../ThirdParty/FFmpeg.AutoGen/Unity/Runtime` 改到同一位置，`AGENTS.md` 的子模块清单相应调整。ABI 只由 MajFFmpeg 固定一处。
4. `.asmdef`：无需修改。`MajdataPlay.Core`、`MajdataPlay.Tests.Game`、`MajdataPlay.Tests.Game.PlayMode` 按名称引用 `MajdataPlay.FFmpeg` / `MajdataPlay.FFmpeg.Recording`，没有 `GUID:` 引用；插件的 `InternalsVisibleTo("MajdataPlay.Tests.Game*")` 保留在插件内。
5. `.gitattributes`：删除 `Assets/Plugins/MajdataPlay/FFmpeg/Native/**` 和 `Tools/FFmpeg/**`、`Tools/Tests/Modules/FFmpegValidation/*.sh` 这几条（父仓库的规则不作用于子模块，本仓库有自己的 `.gitattributes`）。`.gitignore` 中过时的 `/Tools/Tests/FFmpegValidation/bin`、`/obj` 可删。
6. `Tools/Native/VulkanPacing`：`build.ps1`（锁文件、`.build/toolchains`、Vulkan 头路径）、`CMakeLists.txt`（`../../FFmpeg/Native/ThirdParty/Vulkan-Headers/include`）和 `README.md` 引用了 `Tools/FFmpeg`，改为 `Assets/Plugins/MajdataPlay/FFmpeg/Tools~/FFmpeg/...`（或给 VulkanPacing 自己的 Vulkan 头与锁文件）。
7. 文档：`AGENTS.md`（仓库结构中的 `Tools/FFmpeg/`、FFmpegValidation 与 `build.ps1 -Probe` 命令、子模块清单）、`Assets/Tests/README.md`（插件测试位置）、`Tools/Tests/Modules/FFmpegGameValidation/README.md`、`Tools/Tests/Modules/FileSystemValidation/README.md` 中的 FFmpegValidation 命令。在 MajdataPlay 中运行这些验证时，工作目录改为 `Assets/Plugins/MajdataPlay/FFmpeg`，路径换成 `Tools~/...`。
8. `Tools/Tests/Run-UnityTests.ps1`：镜像 `Assets` 时会带上子模块，测试程序集名不变，不需要修改；覆盖率的 `pathFilters` 只排除 `**/Assets/Tests/**`，插件测试源码不在其中，但 `assemblyFilters` 已排除 `MajdataPlay.Tests.*`，结果不变。
9. CI：`.github/workflows/main.yml` 已用 `submodules: recursive`，会同时取得 MajFFmpeg 和其中的 FFmpeg.AutoGen；原生库在 Git LFS（见「原生库体积」），检出步骤需要 `lfs: true`，或在检出后执行 `git submodule foreach --recursive git lfs pull`；下载是匿名的，不需要凭据。

## 留在 MajdataPlay 的内容

- 宿主适配器：`Assets/Scripts/Misc/Diagnostics/MajDebugFFmpegLogSink.cs`、`Assets/Scripts/Misc/Recording/{FileSystemFFmpegOutputFileOpener,MajRenderPipelineFFmpegCaptureBridge,AndroidMediaCodecEncoderQuery}.cs`。
- 录制器 `MajdataPlay.Recording.FFmpegRecorder` 与 `Tools/Tests/Modules/RecorderLifecycleValidation`。
- 游戏侧测试 `Assets/Tests/EditMode/Game/**`、`Assets/Tests/PlayMode/Game/**` 中的 FFmpeg 集成测试，以及 `Tools/Tests/Modules/FFmpegGameValidation`。
- Android Java 包装器（`Assets/Plugins/MajdataPlay/Platform/Android`、`Tools/AndroidJavaWrapper`、`Tools/CSharp/AndroidJavaWrapperGenerator`）。`run-unity.ps1` 的 Android 设备 fixture 仍从宿主复制它们。

## 原生库体积

| | 工作区 | 历史（压缩后的 pack） |
| --- | --- | --- |
| `Native/Windows` | 103 MB | 77.6 MiB |
| `Native/macOS` | 62 MB | 33.0 MiB |
| `Native/Android` | 53 MB | 31.1 MiB |
| `Native/Linux` | 44 MB | 22.3 MiB |
| `Native/iOS` | 33 MB | 18.8 MiB |
| **`Native/` 合计** | **295 MB**（不含 `.git` 的工作区 311 MiB 中的 95%） | **182.8 MiB**（pack 183.8 MiB 中的 99.4%） |

提取之初这些二进制是普通 Git blob：作为子模块，每个使用方都要下载约 184 MiB 的历史并展开约 295 MB 的全部平台二进制，每次重建原生库又向历史追加一套。上表是那时的数字。

**现状：已改用 Git LFS，对象在 GitHub。** `Native/` 下的 `dll`、`dylib`、`a`、`so` 在全部历史里重写为 LFS 指针（`.meta` 仍是普通文本）。仓库没有 `.lfsconfig`，端点由远端地址得出；下载匿名，上传需要仓库的写权限。

- Git 历史的 pack 由 183.8 MiB 降到 1.5 MiB；改用时一套原生库是 75 个 LFS 文件、约 305 MB，全部历史是 249 个对象、928 MB。
- 使用方需要安装 git-lfs。只取部分平台用 `git config lfs.fetchexclude "Native/iOS/**,Native/Linux/**"`（或 `lfs.fetchinclude`），被排除的文件保持为指针，应同时用 sparse-checkout 把它们移出工作区，以免 Unity 导入指针文件。
- 2026-12-25 之前对象在 `lfs.ourtaiko.org`（OurTaiko 自建的 rudolfs）。旧提交自带的 `.lfsconfig` 仍指向该服务器；GitHub 上只有切换时的整套原生库和之后新增的对象。该服务器停用前，应先用 `git lfs fetch --all` 与 `git lfs push --all` 把其余历史对象搬到 GitHub，否则旧提交取不到原生库。
- 已有的检出从旧提交切换过来时，Git LFS 可能仍读取旧的 `.lfsconfig` 而报 404。先用 `GIT_LFS_SKIP_SMUDGE=1 git checkout <提交>` 切换，再执行 `git lfs pull`。
- GitHub 按所属组织计算 LFS 的存储和下载流量，CI 每次完整拉取约 330 MB。

其余方向仍可叠加或替换（均未实施）：

- **浅克隆子模块**：`.gitmodules` 中 `shallow = true`。改用 LFS 后 Git 历史本身已经很小，意义不大。
- **按平台拆仓库**：`MajFFmpeg-Native-Windows` 等作为可选子模块，`.meta` 随文件走，GUID 不变；版本需要成组固定。
- **Release 资源**：Git 中只保留 `.meta`、manifest 与 SHA256，二进制作为 Release 附件由脚本按平台下载并用 `verify-artifacts.py` 校验；仓库最小，但使用方和 CI 多一个获取步骤。

## 待定事项（需维护者决定）

- 仓库名（工作名 MajFFmpeg）、UPM 包名（暂定 `net.majdata.majffmpeg`）和版本号（暂定 0.1.0）；`package.json` 的 `license` 暂写 `GPL-3.0-only`（照 MajRadar），MajdataPlay 是否为 "or later" 请确认。
- 原生库分发方式（上一节）。
- FFmpeg.AutoGen 更新时在本仓库同时移动子模块指针并运行 `sync-autogen.py`；是否在 CI 里用 `--check` 把关。
- Android wrapper fixtures 归属：`run-unity.ps1` 的 Android 内容与编码器 fixture 依赖 MajdataPlay 生成的 Java 绑定和 `AndroidMediaCodecEncoderQuery`，因此仍需要 MajdataPlay 检出。可以把这两个 fixture 移回 MajdataPlay，或给插件一个自带的最小 Android 查询实现。
- `ValidateVulkanPlayerStartup.ps1` 测的是 MajdataPlay 的 Player（`MajdataPlay.exe`），更适合留在 MajdataPlay。
- 插件的 `InternalsVisibleTo("MajdataPlay.Tests.Game")` 等写着游戏测试程序集名（只是名称，不产生引用）；是否改用公开 API 以去掉这层约定。
- 本仓库自己的 CI：`.NET` 验证需要 Unity 的 `UnityEngine.*` 与 `Library/ScriptAssemblies` 程序集，Python 回归可直接在 CI 运行。`DependencySelectionTests`（`test_verify_artifacts.py`）没有替换 `ensure_libvpl_source`，选中 win-x86/x64/linux-x64 时会真的从 GitHub 拉取 intel/libvpl（迁移前就如此），进 CI 前应补上。
- 测试媒体：插件不带示例视频，验证脚本改用参数或 `FFMPEG_TEST_MEDIA`。

## 已验证与未验证

已在本机（macOS，没有 Unity 6000.3.17f1，用 Unity 6000.6.8f1 的程序集做类型检查）运行：

- 提取结果与 `9d0ace3fe` 逐文件一致（861 个 blob）。
- 把本仓库作为子模块加入空仓库并按 README 设置 sparse-checkout：`Recording/`、`Tests/`、`Native/iOS`、`Native/Linux` 从工作区消失，子模块和父仓库的 `git status` 都没有改动（只是 Git 层面，未在 Unity 中导入）。
- 每个插件 asmdef 单独编译（editor、android、linux 定义），引用断言与拆分前相同：播放不引用任何 `MajdataPlay.*`，录制只引用 `MajdataPlay.FFmpeg`；两个测试程序集只引用插件程序集。
- 本仓库原样的 `FFmpegValidation.csproj` 在三种定义下编译，托管检查 **384 assertions PASS**（拆分前 384）；未设置 `UnityScriptAssemblies` 时给出预期错误。
- 插件 NUnit 测试在 Unity 外 **30/30** 通过（拆分前 30）。
- 使用方检查：MajdataPlay 的游戏适配器、游戏侧测试（编译）、隔离 smoke 程序集（编译）和 `FFmpegGameValidation`（**10 assertions PASS**，与拆分前相同；三种定义均编译）改用本仓库的插件和 AutoGen 源码；游戏 NUnit 测试 11/11。
- Python：`FFmpegBuildValidation` 41 个测试中 40 个通过，`test_importer_arm64_cpu_and_disabled_editor` 失败，与拆分前在 MajdataPlay 中的结果相同（既有问题）；`FFmpegArtifactValidation` 50/50；`verify-artifacts.py --targets`（9 个正式目标，含 macOS ARM64 宿主加载）PASS，输出与拆分前一致；`build.sh --probe` 输出与拆分前一致（本机缺少工具链，全部 SKIP）。

未验证：没有在 Unity 6000.3.17f1 中导入或编译（包括作为子模块或 UPM 包导入、`package.json` 与新 `.meta` 的导入结果、sparse-checkout 排除后的编译）；没有在 Editor、Player 或设备上运行任何测试；所有 `.ps1` 脚本未运行（本机没有 PowerShell，也未做语法检查）；`run-*.sh` 只做了 `bash -n` 语法检查；没有构建 FFmpeg 或桥接；没有在 MajdataPlay 中实际替换为子模块。
