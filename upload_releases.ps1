# ============================================================
#  WebNativeBrowser - 一键上传/覆盖全部版本到 GitHub Releases
#  用法:
#    .\upload_releases.ps1 <owner/repo>          # 处理全部 51~58
#    .\upload_releases.ps1 <owner/repo> 51       # 只处理指定版本
#  模式:
#    - tag 不存在 -> 创建 Release 并附加 zip
#    - tag 已存在 -> 覆盖同名附件 (gh release upload --clobber)
#  前置条件: gh CLI 已安装并已 gh auth login 登录
# ============================================================
param(
    [Parameter(Mandatory = $true)][string]$Repo,   # 例如 yourname/WebNativeBrowser
    [string]$Version                                # 可选: 51~58
)

$ErrorActionPreference = 'Stop'
$base = 'e:\webnativebrowser\FabRelease'

# 1. 检查 gh 登录状态
gh auth status *> $null
if ($LASTEXITCODE -ne 0) {
    Write-Error 'gh 未登录，请先运行: gh auth login'
    exit 1
}

# 2. 确定要上传的版本列表
$list = if ($Version) { @($Version) } else { '51','52','53','54','55','56','57','58' }

# 3. 逐个创建 Release 并附加 zip
foreach ($v in $list) {
    $ue = 'UE{0}.{1}' -f $v[0], $v[1]                       # UE5.1
    $zip = Join-Path $base "$ue\WebNativeBrowser-$ue-Win64-Linux-LinuxArm64.zip"
    if (-not (Test-Path $zip)) {
        Write-Warning "跳过(文件不存在): $zip"
        continue
    }

    $tag = "v$($ue.Substring(2)).0"                          # v5.1.0
    $title = "WebNativeBrowser $ue"
    $notes = "WebNativeBrowser 插件 $ue 构建产物（Win64 + Linux + LinuxArm64）`n`n下载后解压到项目 Plugins 目录即可使用。"

    # tag 已存在 -> 覆盖同名附件; 不存在 -> 创建 Release
    gh release view $tag --repo $Repo *> $null
    if ($LASTEXITCODE -eq 0) {
        Write-Host "==> [$ue] 更新已有 Release $tag (覆盖附件)" -ForegroundColor Cyan
        gh release upload $tag $zip --repo $Repo --clobber
        if ($LASTEXITCODE -ne 0) {
            Write-Error "覆盖 $ue 附件失败"
            exit 1
        }
        Write-Host "    [OK] $ue 附件已更新`n" -ForegroundColor Green
        continue
    }

    Write-Host "==> [$ue] 上传 $zip" -ForegroundColor Cyan
    Write-Host "    tag: $tag | repo: $Repo" -ForegroundColor DarkGray
    gh release create $tag $zip --repo $Repo --title $title --notes $notes
    if ($LASTEXITCODE -ne 0) {
        Write-Error "上传 $ue 失败"
        exit 1
    }
    Write-Host "    [OK] $ue 完成`n" -ForegroundColor Green
}

Write-Host "全部完成。查看: https://github.com/$Repo/releases" -ForegroundColor Green
