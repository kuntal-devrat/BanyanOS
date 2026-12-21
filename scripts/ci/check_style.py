#!/usr/bin/env python3
"""Fails on em dashes and on comments longer than one line. Usage: check_style.py [root]"""
import ast
import os
import re
import sys

SLASH = {".kt", ".kts", ".java", ".c", ".h", ".cpp", ".hpp", ".gradle"}
HASH = {".py", ".sh", ".yml", ".yaml", ".toml", ".rc", ".pro", ".properties", ".env"}
HASH_NAMES = {".gitignore", ".editorconfig", ".gitattributes"}
SKIP_DIRS = {".git", "build", ".gradle", ".cxx", "node_modules", "__pycache__", ".android-sdk"}
SKIP_FILES = {"CMakeLists.txt", "LICENSE"}
NOT_COMMENT = ("#!", "#include", "#define", "#if", "#endif", "#else", "#pragma", "#undef", "#elif")
EM_DASH = chr(0x2014)


def runs_slash(lines):
    out, i = [], 0
    while i < len(lines):
        s = lines[i].strip()
        if s.startswith("/*") and "*/" not in s:
            start = i
            while i < len(lines) and "*/" not in lines[i]:
                i += 1
            out.append((start + 1, i - start + 1))
        elif s.startswith("//"):
            start = i
            while i + 1 < len(lines) and lines[i + 1].strip().startswith("//"):
                i += 1
            if i > start:
                out.append((start + 1, i - start + 1))
        i += 1
    return out


def runs_hash(lines):
    out, i = [], 0
    while i < len(lines):
        s = lines[i].strip()
        if s.startswith("#") and not s.startswith(NOT_COMMENT):
            start = i
            while i + 1 < len(lines) and lines[i + 1].strip().startswith("#") and not lines[i + 1].strip().startswith("#!"):
                i += 1
            if i > start:
                out.append((start + 1, i - start + 1))
        i += 1
    return out


def runs_blocks(text, pattern):
    out = []
    for m in re.finditer(pattern, text, re.S):
        span = m.group(0).count("\n")
        if span >= 1:
            out.append((text.count("\n", 0, m.start()) + 1, span + 1))
    return out


def runs_docstrings(text):
    out = []
    try:
        tree = ast.parse(text)
    except SyntaxError:
        return out
    for node in ast.walk(tree):
        if isinstance(node, (ast.Module, ast.ClassDef, ast.FunctionDef, ast.AsyncFunctionDef)) and node.body:
            first = node.body[0]
            if isinstance(first, ast.Expr) and isinstance(first.value, ast.Constant) and isinstance(first.value.value, str):
                span = first.end_lineno - first.lineno
                if span >= 1:
                    out.append((first.lineno, span + 1))
    return out


def main():
    root = sys.argv[1] if len(sys.argv) > 1 else "."
    problems = 0
    for d, dirs, files in os.walk(root):
        dirs[:] = [x for x in dirs if x not in SKIP_DIRS]
        for f in sorted(files):
            if f in SKIP_FILES:
                continue
            p = os.path.join(d, f)
            ext = os.path.splitext(f)[1]
            try:
                text = open(p, encoding="utf-8").read()
            except (UnicodeDecodeError, OSError):
                continue
            rel = os.path.relpath(p, root)
            for n, line in enumerate(text.split("\n"), 1):
                if EM_DASH in line:
                    print(f"{rel}:{n}: em dash")
                    problems += 1
            lines = text.split("\n")
            found = []
            if ext in SLASH:
                found = runs_slash(lines)
            elif ext in HASH or f.endswith(".rc") or f in HASH_NAMES:
                found = runs_hash(lines)
                if ext == ".py":
                    found += runs_docstrings(text)
            elif ext == ".xml":
                found = runs_blocks(text, r"<!--(.*?)-->")
            for line, span in found:
                print(f"{rel}:{line}: comment spans {span} lines")
                problems += 1
    print(f"{problems} style problems")
    return 1 if problems else 0


sys.exit(main())
