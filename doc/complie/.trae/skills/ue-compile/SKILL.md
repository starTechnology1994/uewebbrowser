---
name: "ue-compile"
description: "Compiles WebNativeBrowser plugin for UE5.1-5.9 on Windows and Linux cross-compile. Invoke when user asks to build, compile, package, or deploy the plugin."
---

# UE Compile Skill — WebNativeBrowser

## Environment

### UE Installations (binary, for running UBT)
- `C:\Program Files\Epic Games\UE_5.1\` — UE 5.1
- `C:\Program Files\Epic Games\UE_5.2\` — UE 5.2
- `C:\Program Files\Epic Games\UE_5.3\` — UE 5.3
- `C:\Program Files\Epic Games\UE_5.4\` — UE 5.4 (if installed)
- `C:\Program Files\Epic Games\UE_5.5\` — UE 5.5 (if installed)
- `C:\Program Files\Epic Games\UE_5.6\` — UE 5.6 (if installed)
- `C:\Program Files\Epic Games\UE_5.7\` — UE 5.7 (if installed)
- `C:\Program Files\Epic Games\UE_5.8\` — UE 5.8

### UE Source Code (for reading headers when binary install is incomplete)
- `D:\UE\UnrealEngine-5.1\` — UE 5.1 source
- `D:\UE\UnrealEngine-5.2\` — UE 5.2 source
- `D:\UE\UnrealEngine-5.3\` — UE 5.3 source
- `D:\UE\UnrealEngine-5.4\` — UE 5.4 source
- `D:\UE\UnrealEngine-5.5\` — UE 5.5 source
- `D:\UE\UnrealEngine-5.6\` — UE 5.6 source
- `D:\UE\UnrealEngine-5.7\` — UE 5.7 source
- `D:\UE\UnrealEngine-5.8\` — UE 5.8 source

### Linux Cross-Compile Toolchains
Location: `C:\UnrealToolchains\`

| UE Version | Toolchain Directory | Clang Version | GLIBC |
|---|---|---|---|
| 5.1 | `v20_clang-13.0.1-centos7` | 13.0.1 | 2.17 |
| 5.2 | `v21_clang-15.0.1-centos7` | 15.0.1 | 2.17 |
| 5.3 | `v22_clang-16.0.6-centos7` | 16.0.6 | 2.17 |
| 5.4 | `v22_clang-16.0.6-centos7` | 16.0.6 | 2.17 |
| 5.5 | `v23_clang-18.1.0-rockylinux8` | 18.1.0 | 2.28 |
| 5.6 | `v25_clang-18.1.0-rockylinux8` | 18.1.0 | 2.28 |
| 5.7 | `v26_clang-20.1.8-rockylinux8` | 20.1.8 | 2.28 |
| 5.8 | `v26_clang-20.1.8-rockylinux8` | 20.1.8 | 2.28 |

### Project Directories
- `e:\webnativebrowser\UE51_WebNative\` — UE 5.1 project
- `e:\webnativebrowser\UE53_WebNative\` — UE 5.3 project
- (Add more project directories as they are created)

Each project contains:
- `UE5X_WebNative.uproject` — UE project file
- `Plugins\WebNativeBrowser\` — The plugin to compile
- `Source\UE5X_WebNative.Target.cs` — Game target
- `Source\UE5X_WebNativeEditor.Target.cs` — Editor target

---

## Compilation Procedures

### Step 0: Determine the UE Version and Target Platform

Before compiling, you MUST identify:
1. **UE version** (5.1, 5.2, 5.3, 5.4, 5.5, 5.6, 5.7, 5.8)
2. **Target platform** (Win64 or Linux)
3. **Build configuration** (Development, Shipping, Debug)

The UE version is determined by the project directory name (e.g., `UE51_WebNative` = UE 5.1).

### Windows Build (Win64)

#### Method A: Build Plugin via UBT (Recommended for plugin-only builds)

```powershell
# Set variables based on UE version
$UERoot = "C:\Program Files\Epic Games\UE_5.1\Engine"
$UProject = "e:\webnativebrowser\UE51_WebNative\UE51_WebNative.uproject"
$PluginName = "WebNativeBrowser"

# Build the plugin for Win64 Development
& "$UERoot\Build\BatchFiles\Build.bat" `
    "$PluginNameEditor" `
    Win64 Development `
    -Project="$UProject" `
    -WaitMutex
```

#### Method B: Build via UBT directly (more control)

```powershell
$UERoot = "C:\Program Files\Epic Games\UE_5.1\Engine"
$UProject = "e:\webnativebrowser\UE51_WebNative\UE51_WebNative.uproject"
$UAT = "$UERoot\Build\BatchFiles\RunUAT.bat"

# Build plugin
& "$UAT" BuildPlugin `
    -Plugin="e:\webnativebrowser\UE51_WebNative\Plugins\WebNativeBrowser\WebNativeBrowser.uplugin" `
    -Package="e:\webnativebrowser\UE51_WebNative\Plugins\WebNativeBrowser\Binaries\Win64" `
    -TargetPlatforms=Win64 `
    -Configuration=Development `
    -WriteVersionInfo
```

#### Method C: Build project (includes plugin) via UBT

```powershell
$UERoot = "C:\Program Files\Epic Games\UE_5.1\Engine"
$UProject = "e:\webnativebrowser\UE51_WebNative\UE51_WebNative.uproject"

# Generate project files first (if needed)
& "$UERoot\Binaries\DotNET\UnrealBuildTool\UnrealBuildTool.exe" `
    -ProjectFiles `
    -Project="$UProject" `
    -Game `
    -Engine

# Build editor target
& "$UERoot\Binaries\DotNET\UnrealBuildTool\UnrealBuildTool.exe" `
    "UE51_WebNativeEditor" `
    Win64 Development `
    -Project="$UProject" `
    -WaitMutex
```

### Linux Cross-Compile (from Windows)

**CRITICAL: You MUST switch the toolchain environment before cross-compiling for Linux.**

#### Step 1: Switch Linux Toolchain

The toolchain switcher sets the `LINUX_MULTIARCH_ROOT` environment variable. This MUST be done before any Linux cross-compile.

**Option A: Use the interactive switcher script**
```powershell
# Run the switcher (interactive — user picks version)
& "e:\webnativebrowser\switch_ue_toolchain.bat"
```

**Option B: Set the environment variable directly in PowerShell (non-interactive)**

```powershell
# For UE 5.1:
[System.Environment]::SetEnvironmentVariable('LINUX_MULTIARCH_ROOT', 'C:\UnrealToolchains\v20_clang-13.0.1-centos7', 'User')

# For UE 5.2:
[System.Environment]::SetEnvironmentVariable('LINUX_MULTIARCH_ROOT', 'C:\UnrealToolchains\v21_clang-15.0.1-centos7', 'User')

# For UE 5.3 or 5.4:
[System.Environment]::SetEnvironmentVariable('LINUX_MULTIARCH_ROOT', 'C:\UnrealToolchains\v22_clang-16.0.6-centos7', 'User')

# For UE 5.5:
[System.Environment]::SetEnvironmentVariable('LINUX_MULTIARCH_ROOT', 'C:\UnrealToolchains\v23_clang-18.1.0-rockylinux8', 'User')

# For UE 5.6:
[System.Environment]::SetEnvironmentVariable('LINUX_MULTIARCH_ROOT', 'C:\UnrealToolchains\v25_clang-18.1.0-rockylinux8', 'User')

# For UE 5.7, 5.8 or 5.9:
[System.Environment]::SetEnvironmentVariable('LINUX_MULTIARCH_ROOT', 'C:\UnrealToolchains\v26_clang-20.1.8-rockylinux8', 'User')
```

**IMPORTANT: After setting the environment variable, you MUST restart the terminal/IDE for the change to take effect.** The `LINUX_MULTIARCH_ROOT` is read by UBT at startup, not at build time.

To verify the current toolchain:
```powershell
[System.Environment]::GetEnvironmentVariable('LINUX_MULTIARCH_ROOT', 'User')
```

#### Step 2: Cross-Compile for Linux

After switching the toolchain AND restarting the terminal:

```powershell
$UERoot = "C:\Program Files\Epic Games\UE_5.1\Engine"
$UProject = "e:\webnativebrowser\UE51_WebNative\UE51_WebNative.uproject"

# Build for Linux (cross-compile from Windows)
& "$UERoot\Build\BatchFiles\Build.bat" `
    "UE51_WebNative" `
    Linux Development `
    -Project="$UProject" `
    -WaitMutex
```

For Development build:
```powershell
& "$UERoot\Build\BatchFiles\Build.bat" `
    "UE51_WebNative" `
    Linux Shipping `
    -Project="$UProject" `
    -WaitMutex
```

#### Step 3: Package for Linux

```powershell
$UERoot = "C:\Program Files\Epic Games\UE_5.1\Engine"
$UProject = "e:\webnativebrowser\UE51_WebNative\UE51_WebNative.uproject"

& "$UERoot\Build\BatchFiles\RunUAT.bat" `
    BuildPlugin `
    -Plugin="e:\webnativebrowser\UE51_WebNative\Plugins\WebNativeBrowser\WebNativeBrowser.uplugin" `
    -Package="e:\webnativebrowser\UE51_WebNative\Plugins\WebNativeBrowser\Binaries\Linux" `
    -TargetPlatforms=Linux `
    -Configuration=Development
```

---

## Packaging (Game Package, not plugin package)

When the user says "打包" (package), they want a **standalone game build** deployed to the project's `Release` folder.

### Output Directory Convention

All packages go under `<ProjectDir>\Release\`:

| Platform | Output Path | Example (UE 5.1) |
|---|---|---|
| Windows | `Release\Windows\` | `e:\webnativebrowser\UE51_WebNative\Release\Windows\` |
| Linux | `Release\Linux<XX>\` (XX = UE minor version) | `e:\webnativebrowser\UE51_WebNative\Release\Linux51\` |

### Windows Packaging

**Steps:**
1. Delete `Release\Windows\` if it exists (clean old build)
2. Run UAT `BuildCookRun` to cook and package the game

```powershell
# Variables — adjust UE version and project dir accordingly
$UERoot    = "C:\Program Files\Epic Games\UE_5.1\Engine"
$UProject  = "e:\webnativebrowser\UE51_WebNative\UE51_WebNative.uproject"
$ProjectDir = "e:\webnativebrowser\UE51_WebNative"
$ReleaseDir = "$ProjectDir\Release"
$WinOutput  = "$ReleaseDir\Windows"
$TargetName = "UE51_WebNative"   # Must match the .uproject Module name

# Step 1: Clean old Windows build
if (Test-Path $WinOutput) {
    Remove-Item -Path $WinOutput -Recurse -Force
    Write-Host "Deleted old Windows package: $WinOutput"
}

# Ensure Release dir exists
New-Item -ItemType Directory -Path $ReleaseDir -Force | Out-Null

# Step 2: Cook and package
& "$UERoot\Build\BatchFiles\RunUAT.bat" `
    BuildCookRun `
    -project="$UProject" `
    -noP4 `
    -platform=Win64 `
    -clientconfig=Development `
    -cook -build -stage -pak -archive `
    -archivedirectory="$WinOutput" `
    -nodebuginfo `
    -nocompileeditor `
    -SkipCookAgainstEditor `
    -target="$TargetName"
```

**Result:** Standalone Windows game at `Release\Windows\WindowsNoEditor\UE51_WebNative.exe`

### Linux Packaging

**Steps:**
1. Determine the Linux folder name: `Linux` + UE minor version (e.g., UE 5.1 → `Linux51`, UE 5.3 → `Linux53`, UE 5.8 → `Linux58`)
2. Delete `Release\Linux<XX>\` if it exists (clean old build)
3. Delete `Release\Linux<XX>.zip` if it exists (clean old archive)
4. Switch the Linux cross-compile toolchain (see Step 1 of Linux Cross-Compile above) — **CRITICAL, must be done first**
5. Restart terminal after toolchain switch (or set env var in current session)
6. Run UAT `BuildCookRun` with `-platform=Linux`

```powershell
# Variables — adjust UE version and project dir accordingly
$UERoot     = "C:\Program Files\Epic Games\UE_5.1\Engine"
$UProject   = "e:\webnativebrowser\UE51_WebNative\UE51_WebNative.uproject"
$ProjectDir = "e:\webnativebrowser\UE51_WebNative"
$ReleaseDir = "$ProjectDir\Release"
$UEMinor    = "51"    # UE 5.1 → "51", UE 5.3 → "53", UE 5.8 → "58"
$LinuxDir   = "$ReleaseDir\Linux$UEMinor"
$LinuxZip   = "$ReleaseDir\Linux$UEMinor.zip"
$TargetName = "UE51_WebNative"

# Step 1: Clean old Linux build AND old zip archive
if (Test-Path $LinuxDir) {
    Remove-Item -Path $LinuxDir -Recurse -Force
    Write-Host "Deleted old Linux package: $LinuxDir"
}
if (Test-Path $LinuxZip) {
    Remove-Item -Path $LinuxZip -Force
    Write-Host "Deleted old Linux archive: $LinuxZip"
}

# Ensure Release dir exists
New-Item -ItemType Directory -Path $ReleaseDir -Force | Out-Null

# Step 2: CRITICAL — Set Linux toolchain env var for current session
# (Must match the UE version — see toolchain table above)
$env:LINUX_MULTIARCH_ROOT = "C:\UnrealToolchains\v20_clang-13.0.1-centos7"  # UE 5.1
# For UE 5.2: "C:\UnrealToolchains\v21_clang-15.0.1-centos7"
# For UE 5.3/5.4: "C:\UnrealToolchains\v22_clang-16.0.6-centos7"
# For UE 5.5: "C:\UnrealToolchains\v23_clang-18.1.0-rockylinux8"
# For UE 5.6: "C:\UnrealToolchains\v25_clang-18.1.0-rockylinux8"
# For UE 5.7/5.8/5.9: "C:\UnrealToolchains\v26_clang-20.1.8-rockylinux8"

# Step 3: Cook and package for Linux (cross-compile from Windows)
& "$UERoot\Build\BatchFiles\RunUAT.bat" `
    BuildCookRun `
    -project="$UProject" `
    -noP4 `
    -platform=Linux `
    -clientconfig=Development `
    -cook -build -stage -pak -archive `
    -archivedirectory="$LinuxDir" `
    -nodebuginfo `
    -nocompileeditor `
    -SkipCookAgainstEditor `
    -target="$TargetName"
```

**Result:** Standalone Linux game at `Release\Linux51\LinuxNoEditor\UE51_WebNative/Binaries/Linux/UE51_WebNative`

### Linux Folder Naming Convention

The Linux output folder name is determined by the UE version:

| UE Version | UE Minor String | Linux Folder Name | Linux Zip Name |
|---|---|---|---|
| 5.1 | `51` | `Linux51` | `Linux51.zip` |
| 5.2 | `52` | `Linux52` | `Linux52.zip` |
| 5.3 | `53` | `Linux53` | `Linux53.zip` |
| 5.4 | `54` | `Linux54` | `Linux54.zip` |
| 5.5 | `55` | `Linux55` | `Linux55.zip` |
| 5.6 | `56` | `Linux56` | `Linux56.zip` |
| 5.7 | `57` | `Linux57` | `Linux57.zip` |
| 5.8 | `58` | `Linux58` | `Linux58.zip` |

### Packaging Notes

1. **Always clean before packaging.** Delete the old output folder (and old zip for Linux) before starting a new build to avoid stale files mixing in.
2. **Linux toolchain MUST be set before packaging.** If `LINUX_MULTIARCH_ROOT` is not set correctly, the build will fail with cryptic linker errors. Set it in the current session via `$env:LINUX_MULTIARCH_ROOT` for immediate use, or via `[System.Environment]::SetEnvironmentVariable(..., 'User')` for persistence (requires terminal restart).
3. **Development config is the default for packages.** Use `-clientconfig=Development` for debugging/logs. Change to `Shipping` for release builds.
4. **The `-target` name** must match the Target.cs filename (e.g., `UE51_WebNative` for `UE51_WebNative.Target.cs`).
5. **Archive structure:** UAT creates `<archivedirectory>/<Platform>NoEditor/` subfolder automatically. The final executable is nested inside.

---

## UE Version to Path Mapping

| UE Version | Engine Binary Path | Source Path | Project Dir | Toolchain |
|---|---|---|---|---|
| 5.1 | `C:\Program Files\Epic Games\UE_5.1\Engine` | `D:\UE\UnrealEngine-5.1` | `e:\webnativebrowser\UE51_WebNative` | v20_clang-13.0.1-centos7 |
| 5.2 | `C:\Program Files\Epic Games\UE_5.2\Engine` | `D:\UE\UnrealEngine-5.2` | `e:\webnativebrowser\UE52_WebNative` | v21_clang-15.0.1-centos7 |
| 5.3 | `C:\Program Files\Epic Games\UE_5.3\Engine` | `D:\UE\UnrealEngine-5.3` | `e:\webnativebrowser\UE53_WebNative` | v22_clang-16.0.6-centos7 |
| 5.4 | `C:\Program Files\Epic Games\UE_5.4\Engine` | `D:\UE\UnrealEngine-5.4` | `e:\webnativebrowser\UE54_WebNative` | v22_clang-16.0.6-centos7 |
| 5.5 | `C:\Program Files\Epic Games\UE_5.5\Engine` | `D:\UE\UnrealEngine-5.5` | `e:\webnativebrowser\UE55_WebNative` | v23_clang-18.1.0-rockylinux8 |
| 5.6 | `C:\Program Files\Epic Games\UE_5.6\Engine` | `D:\UE\UnrealEngine-5.6` | `e:\webnativebrowser\UE56_WebNative` | v25_clang-18.1.0-rockylinux8 |
| 5.7 | `C:\Program Files\Epic Games\UE_5.7\Engine` | `D:\UE\UnrealEngine-5.7` | `e:\webnativebrowser\UE57_WebNative` | v26_clang-20.1.8-rockylinux8 |
| 5.8 | `C:\Program Files\Epic Games\UE_5.8\Engine` | `D:\UE\UnrealEngine-5.8` | `e:\webnativebrowser\UE58_WebNative` | v26_clang-20.1.8-rockylinux8 |

---

## Common Issues and Solutions

### 1. "LINUX_MULTIARCH_ROOT not set or invalid"
- **Cause**: Linux cross-compile attempted without switching toolchain
- **Fix**: Run `switch_ue_toolchain.bat` or set the env var manually, then restart terminal

### 2. "Could not find UnrealBuildTool"
- **Cause**: UE binary install path is wrong
- **Fix**: Verify `C:\Program Files\Epic Games\UE_5.X\Engine\Binaries\DotNET\UnrealBuildTool\` exists

### 3. "Module not found" or "Plugin not found"
- **Cause**: `.uproject` file references a plugin that doesn't exist at the expected path
- **Fix**: Verify the plugin is in `Plugins\WebNativeBrowser\` under the project root

### 4. CEF header errors
- **Cause**: CEF third-party headers not found
- **Fix**: Verify `Plugins\WebNativeBrowser\Source\ThirdParty\CEF\Include\` exists and contains `include\cef_*.h`

### 5. Vulkan loader link errors (Linux)
- **Cause**: VulkanLoader module not built or wrong architecture
- **Fix**: Verify `Plugins\WebNativeBrowser\Binaries\ThirdParty\VulkanLoader\Linux\x86_64\libvulkan.so.1` exists

### 6. Compile errors after modifying code
- **Cause**: Stale build cache
- **Fix**: Delete `Binaries\Win64\` or `Binaries\Linux\` and `Intermediate\` folders, then rebuild

---

## Build Verification Checklist

After a successful build, verify:
1. **Windows**: `Plugins\WebNativeBrowser\Binaries\Win64\UnrealEditor-WebNativeBrowser.dll` exists
2. **Linux**: `Plugins\WebNativeBrowser\Binaries\Linux\UnrealEditor-WebNativeBrowser.so` exists (editor) or `UE5X_WebNative/Binaries/Linux/UE5X_WebNative` exists (game)
3. **Helper**: `Plugins\WebNativeBrowser\Binaries\Win64\` or `\Linux\` contains `WebNativeBrowserHelper.dll`/`.so`
4. **CEF Runtime**: `Plugins\WebNativeBrowser\Binaries\ThirdParty\CEF\Win64\` (or `Linux\x86_64\`) contains `libcef.dll`/`.so` and resources

---

## Important Notes

1. **Always restart the terminal after switching the Linux toolchain.** The `LINUX_MULTIARCH_ROOT` environment variable is read by UBT at process startup.
2. **Use the correct UE version path.** Mixing UE 5.1 headers with 5.3 tools will cause cryptic compile errors.
3. **When reading source code for analysis**, prefer `D:\UE\UnrealEngine-5.X\` over `C:\Program Files\Epic Games\UE_5.X\` — the source tree has complete headers and .cpp files, while the binary install only has headers.
4. **Build configurations**: Use `Development` for testing, `Shipping` for release. `Debug` requires debug UE symbols.
5. **Cross-compile produces Linux binaries on Windows.** The resulting `.so` files can be deployed to any Linux machine with compatible GLIBC (2.17+ for v20-v22 toolchains, 2.28+ for v23+ toolchains).
