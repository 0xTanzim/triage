#!/usr/bin/env python3
"""Gate 1 & Gate 3 C++26 anti-pattern scanner for triage."""
import argparse
import json
import pathlib
import re
import sys

RULES = [
    ("raw_new_delete", re.compile(r"\b(?:new\s+[A-Za-z_:]|delete\s*(?:\[\])?\s*[A-Za-z_])"),
     "Replace raw new/delete with stack values or std::make_unique/make_shared."),
    ("legacy_c_alloc", re.compile(r"\b(?:malloc|calloc|realloc|free|atoi|atol|strtol|strtod|strcpy|strcat)\s*\("),
     "Replace legacy C alloc/conversion/string functions with RAII / std::from_chars."),
    ("printf_family", re.compile(r"\b(?:std::)?(?:v?printf|v?fprintf|v?sprintf|v?snprintf)\s*\("),
     "Replace printf-family with std::print / std::println / std::format."),
    ("null_macro", re.compile(r"\bNULL\b"), "Use nullptr instead of NULL."),
    ("std_endl", re.compile(r"\bstd::endl\b"), "Use '\\n' or std::println instead of std::endl."),
    ("reinterpret_cast", re.compile(r"\breinterpret_cast\b"),
     "Replace reinterpret_cast with std::bit_cast or aligned std::memcpy."),
    ("legacy_std_function", re.compile(r"\bstd::function\b"),
     "Use std::function_ref / std::move_only_function / std::copyable_function."),
    ("bare_std_thread_or_async", re.compile(r"\b(?:std::thread\b|std::async\b|\.detach\s*\()"),
     "Use std::jthread + std::stop_token (declared last)."),
    ("std_regex", re.compile(r"\bstd::(?:w?regex|regex_match|regex_search)\b"),
     "Avoid std::regex; use string_view parsing."),
    ("std_vector_bool", re.compile(r"\bstd::vector\s*<\s*bool\s*>"),
     "Use std::vector<std::uint8_t> or std::bitset instead of std::vector<bool>."),
    ("unnamed_lock_guard", re.compile(r"\bstd::(?:scoped_lock|lock_guard|unique_lock)\s*(?:<[^>]+>)?\s*\{[^}]*\}\s*;"),
     "Name every RAII lock guard (e.g., std::scoped_lock lock{mtx};)."),
    ("using_ns_in_header", re.compile(r"\busing\s+namespace\b"),
     "Never place using namespace in headers (SF.7).", ".hpp"),
    ("c_array", re.compile(r"\b(?:char|unsigned char|std::uint8_t|std::uint16_t|std::uint64_t|int|double|struct\s+\w+)\s+\w+\s*\[\s*\d*\s*\]"),
     "Use std::array<T, N> instead of C arrays."),
    ("cpp29_hallucination", re.compile(r"\b(?:trivially_relocatable_if_eligible|std::views::slice|std::ranges::any_view)\b"),
     "Do not emit removed/C++29 proposals in C++26 code."),
]


def strip_comments_and_strings(line: str) -> str:
    out = []
    i = 0
    in_str = False
    while i < len(line):
        if line[i] == '"' and (i == 0 or line[i - 1] != '\\'):
            in_str = not in_str
            out.append(' ')
            i += 1
            continue
        if not in_str and line[i:i + 2] == "//":
            break
        out.append(' ' if in_str else line[i])
        i += 1
    return "".join(out)


def scan(paths: list[pathlib.Path]) -> list[dict]:
    findings = []
    for path in paths:
        lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
        in_block_comment = False
        for lineno, raw in enumerate(lines, 1):
            text = raw
            if "/*" in text:
                text = re.sub(r"/\*.*?\*/", " ", text)
                if "/*" in text:
                    in_block_comment = True
                    text = text.split("/*", 1)[0]
            elif in_block_comment:
                if "*/" in text:
                    in_block_comment = False
                    text = text.split("*/", 1)[1]
                else:
                    continue
            code = strip_comments_and_strings(text)
            if not code.strip():
                continue
            for rule in RULES:
                name, rx, fix = rule[0], rule[1], rule[2]
                ext_only = rule[3] if len(rule) > 3 else None
                if ext_only and path.suffix != ext_only:
                    continue
                if rx.search(code):
                    findings.append({
                        "file": str(path),
                        "line": lineno,
                        "rule": name,
                        "fix_hint": fix,
                        "snippet": raw.strip(),
                    })
    return findings


def main() -> int:
    ap = argparse.ArgumentParser(description="Enforce C++26 Gate 1/3 anti-pattern rules.")
    ap.add_argument("--json", action="store_true", help="Emit structured JSON on stdout.")
    ap.add_argument("files", nargs="*", help="Optional paths (defaults to src/).")
    args = ap.parse_args()

    targets = [pathlib.Path(p) for p in args.files] if args.files else sorted(
        list(pathlib.Path("src").rglob("*.hpp")) + list(pathlib.Path("src").rglob("*.cpp"))
    )
    findings = scan(targets)
    if args.json:
        print(json.dumps({"passed": len(findings) == 0, "count": len(findings), "findings": findings}, indent=2))
    else:
        for f in findings:
            print(f"{f['file']}:{f['line']}: [{f['rule']}] {f['fix_hint']}\n  {f['snippet']}", file=sys.stderr)
        print(f"cpp26_anti_pattern_gate: {len(findings)} finding(s)", file=sys.stderr)
    return 0 if not findings else 2


if __name__ == "__main__":
    raise SystemExit(main())
