"""Find definitions in upstream units that sit inside a guard the console compiler does not take.

Upstream writes `#if !defined(_XBOX) || defined(__clang__)` (and a few spellings of the same) around two kinds of
code: PC-only behaviour, and definitions that its own byte-matching console build takes from the retail image by
address. A relinked console build needs the second kind. scan() reports column-0 definitions and the guard around
each, so the build can switch on exactly the guards that hold a definition the link is missing.
"""
import re

PC_GUARD = re.compile(r"__clang__|!\s*defined\s*\(\s*_XBOX\s*\)")
NOT_CLANG = re.compile(r"!\s*defined\s*\(\s*__clang__\s*\)")
IDENT = re.compile(r"\b([A-Za-z_][A-Za-z0-9_]{5,})\s*(?=\(|\[|=|;)")


def scan(text):
    """[(identifier, line index of the definition, line index of the enclosing PC-only #if)] for a unit's text."""
    out = []
    stack = []   # [line index, is PC-only and still in its first branch]
    for no, line in enumerate(text.split("\n")):
        s = line.strip()
        if re.match(r"#\s*if", s):
            stack.append([no, bool(PC_GUARD.search(s)) and not NOT_CLANG.search(s)])
            continue
        if re.match(r"#\s*(else|elif)", s):
            if stack:
                stack[-1][1] = False
            continue
        if re.match(r"#\s*endif", s):
            if stack:
                stack.pop()
            continue
        guard = next((g for g in reversed(stack) if g[1]), None)
        if guard is None or line[:1] in (" ", "\t", "/", "#", "}", "\r", ""):
            continue
        t = line.rstrip()
        if t.endswith(");") or (t.startswith("extern ") and t.endswith(";") and "=" not in t):
            continue   # a prototype or a declaration
        for ident in IDENT.findall(line):
            out.append((ident, no, guard[0]))
    return out


def identifier_of(symbol):
    """The source identifier of a linker symbol, or None when it is not a plain name (operators, constructors)."""
    if symbol.startswith("??"):
        return None
    ident = symbol.lstrip("?").split("@")[0] if symbol.startswith("?") else symbol
    return ident if len(ident) >= 6 else None
