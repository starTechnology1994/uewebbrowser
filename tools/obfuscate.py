#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
WebNativeBrowser 交付包源码混淆器
- 状态机扫描：字符串/raw string/字符/行注释/块注释互不干扰
- 清除 // 与 /* */ 注释（保留行号）
- 将文件级 static 函数 / 静态变量重命名为无意义短名（不影响编译，仅增加阅读难度）

用法:
    python obfuscate.py <in.cpp> [out.cpp] [--no-rename]
    不提供 out 时直接覆盖 in（就地混淆）。
    --no-rename  只清除注释，不重命名符号（用于 .h 头文件，
                  避免类内 static 成员声明/定义分离破坏编译）。
"""
import re
import sys

_STR_PREFIX = "\x00WNS"
_STR_SUFFIX = "\x00"


def lex(src):
    """状态机扫描：把字符串/字符/raw string 替换为占位符，删除注释（保留行号）。
    返回 (code文本, 字符串表)。"""
    out = []
    strings = []
    i = 0
    n = len(src)
    while i < n:
        c = src[i]
        # 行注释
        if c == "/" and i + 1 < n and src[i + 1] == "/":
            j = src.find("\n", i)
            i = j if j >= 0 else n
            continue
        # 块注释（保留行号）
        if c == "/" and i + 1 < n and src[i + 1] == "*":
            j = src.find("*/", i + 2)
            if j < 0:
                j = n - 2
            out.append("\n" * src[i : j + 2].count("\n"))
            i = j + 2
            continue
        # raw string: R"delim(...)delim"
        if c == "R" and i + 1 < n and src[i + 1] == '"':
            m = re.match(r'R"([A-Za-z_]*?)\(', src[i:])
            if m:
                delim = m.group(1)
                end = src.find(")" + delim + '"', i + m.end())
                if end >= 0:
                    end += len(")" + delim + '"')
                    strings.append(src[i:end])
                    out.append(f"{_STR_PREFIX}{len(strings) - 1}{_STR_SUFFIX}")
                    i = end
                    continue
        # 双引号字符串
        if c == '"':
            j = i + 1
            while j < n:
                if src[j] == "\\":
                    j += 2
                    continue
                if src[j] == '"':
                    j += 1
                    break
                j += 1
            strings.append(src[i:j])
            out.append(f"{_STR_PREFIX}{len(strings) - 1}{_STR_SUFFIX}")
            i = j
            continue
        # 单引号字符
        if c == "'":
            j = i + 1
            while j < n:
                if src[j] == "\\":
                    j += 2
                    continue
                if src[j] == "'":
                    j += 1
                    break
                j += 1
            strings.append(src[i:j])
            out.append(f"{_STR_PREFIX}{len(strings) - 1}{_STR_SUFFIX}")
            i = j
            continue
        out.append(c)
        i += 1
    return "".join(out), strings


def restore_strings(src, strings):
    def restore(m):
        return strings[int(m.group(1))]

    return re.sub(
        re.escape(_STR_PREFIX) + r"(\d+)" + re.escape(_STR_SUFFIX), restore, src
    )


def extract_static_symbols(src):
    """提取文件级 static 函数名与静态变量名（按出现顺序去重）。

    实现：定位每个 static 关键字，向后扫描到 ( 视为函数（取 ( 前标识符），
    遇到 ; = { , 视为变量声明（跳过）。static_cast / static_assert 因
    \b 边界不匹配，天然排除。
    """
    symbols = []

    def add(name):
        # Gvk* 是 Vulkan 函数指针变量，被 LOAD_VK G##name 宏拼接引用，改名会破坏宏展开
        if name and name not in symbols and not name.startswith("Gvk"):
            symbols.append(name)

    i = 0
    n = len(src)
    while True:
        m = re.search(r"\bstatic\b", src[i:])
        if not m:
            break
        pos = i + m.end()
        # 跳过 constexpr（模板/编译期符号，保守不改）
        tail = src[pos : pos + 12]
        if re.match(r"\s*constexpr\b", tail):
            i = pos
            continue
        j = pos
        depth = 0
        while j < n:
            ch = src[j]
            if ch == "<":
                depth += 1
            elif ch == ">":
                depth -= 1
            # 模板参数列表内的 `,` `=` `(` 不终止（如 static TMap<int32, X>）
            if ch == ";" or ch == "{" or (
                depth <= 0 and ch in "(,="):
                k = j - 1
                while k >= pos and (src[k].isspace()):
                    k -= 1
                end = k + 1
                while k >= pos and (src[k].isalnum() or src[k] == "_"):
                    k -= 1
                add(src[k + 1 : end])
                break
            j += 1
        i = pos
    return symbols


def rename_symbols(src, symbols):
    """把符号替换为 _o1/_o2/...（词边界；跳过 ->name/.name/::name 形式的成员访问）。"""
    for i, name in enumerate(symbols):
        newname = f"_o{i + 1}"
        src = re.sub(
            r"(?<![A-Za-z0-9_.\->])" + re.escape(name) + r"(?![A-Za-z0-9_])",
            newname,
            src,
        )
    return src


def obfuscate_text(src, bRename=True):
    """对单文件文本执行混淆，返回 (结果文本, 符号列表)。"""
    lines = src.split("\n")
    header = lines[0] + "\n" if lines and lines[0] else ""
    body = "\n".join(lines[1:])

    code, strings = lex(body)
    symbols = extract_static_symbols(code) if bRename else []
    if bRename:
        code = rename_symbols(code, symbols)
    body = restore_strings(code, strings)
    return header + body, symbols


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    bRename = "--no-rename" not in sys.argv[1:]
    if len(args) < 1:
        print(__doc__)
        sys.exit(1)
    src_path = args[0]
    dst_path = args[1] if len(args) > 1 else src_path
    with open(src_path, "r", encoding="utf-8", errors="replace") as f:
        src = f.read()
    result, symbols = obfuscate_text(src, bRename)
    with open(dst_path, "w", encoding="utf-8", newline="\n") as f:
        f.write(result)
    mode = "comments-only" if not bRename else "renamed"
    print(f"[OK] {dst_path}  ({mode}, {len(symbols)} symbols)")


if __name__ == "__main__":
    main()
