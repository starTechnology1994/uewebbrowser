// Copyright (c) 2026 StarTechnology. All rights reserved.
//
// 平台相关能力：机器指纹、系统启动时间（零 UE 依赖）。

#pragma once

#include <cstdint>
#include <string>

namespace wnb
{

// 生成机器指纹：硬件特征 -> SHA256 -> 前 16 字节 hex
std::string GetMachineId();

// 系统启动时间（unix 秒）。失败返回 0。
int64_t GetSystemBootTime();

// 运行环境标记：宿主层（UE 模块）启动时显式传入"是否为编辑器环境"，
// 比进程名检测更可靠。库内 IsEditorProcess() 优先使用该标记；
// 未设置时（独立运行/自测）回退进程名检测。
void SetEditorProcess(bool bIsEditor);

// 是否为 UE 编辑器环境（UnrealEditor/UE4Editor）。编辑器环境不显示水印、
// 不做授权降级；优先返回 SetEditorProcess 标记，未设置时按进程名推断。
bool IsEditorProcess();

} // namespace wnb
