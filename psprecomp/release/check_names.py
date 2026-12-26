#!/usr/bin/env python3
"""Finds names a Python file uses and nothing in it defines: a NameError that waits until that line runs. build_release.py runs it over every
script that ships in a release or builds one. Python 3 standard library only.

  check_names.py [FILE | FOLDER ...]      default: games/dissidia/tools, release, toolchain, android, runtime

Exit code 1 when a name is undefined or a file does not parse. A file with "from x import *" is skipped (its names are not known here).
"""
import ast
import builtins
import os
import symtable
import sys

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
DEFAULT = ("games/dissidia/tools", "release", "toolchain", "android", "runtime")
MODULE_NAMES = {"__file__", "__name__", "__doc__", "__package__", "__spec__", "__loader__", "__builtins__", "__path__", "__annotations__"}


def tables(t):
    yield t
    for c in t.get_children():
        yield from tables(c)


def undefined(text, name="<text>"):
    """[(line, name)] of the undefined names in this source text."""
    tree = ast.parse(text, name)
    if any(isinstance(n, ast.ImportFrom) and any(a.name == "*" for a in n.names) for n in ast.walk(tree)):
        return []
    top = symtable.symtable(text, name, "exec")
    known = set(dir(builtins)) | MODULE_NAMES
    known |= {s.get_name() for s in top.get_symbols() if s.is_assigned() or s.is_imported() or s.is_namespace()}
    for t in tables(top):   # "global x" in a function, assigned there
        known |= {s.get_name() for s in t.get_symbols() if s.is_declared_global() and s.is_assigned()}
    bad = {s.get_name() for t in tables(top) for s in t.get_symbols() if s.is_referenced() and s.is_global() and s.get_name() not in known}
    first = {}
    for n in ast.walk(tree):
        if isinstance(n, ast.Name) and n.id in bad:
            first[n.id] = min(n.lineno, first.get(n.id, n.lineno))
    return sorted((first.get(b, 0), b) for b in bad)


def main(argv):
    files = []
    for p in argv or [os.path.join(REPO, d) for d in DEFAULT]:
        if os.path.isfile(p):
            files.append(p)
            continue
        for dp, dns, fns in os.walk(p):
            dns[:] = sorted(d for d in dns if d != "__pycache__" and not d.startswith("."))
            files += [os.path.join(dp, f) for f in sorted(fns) if f.endswith(".py")]
    n = 0
    for f in files:
        try:
            with open(f, encoding="utf-8") as h:
                found = undefined(h.read(), f)
        except (SyntaxError, UnicodeDecodeError) as e:
            found = [(getattr(e, "lineno", 0) or 0, "does not parse: %s" % e)]
        for line, what in found:
            print("%s:%d: undefined name %s" % (os.path.relpath(f, REPO), line, what))
            n += 1
    print("%d files, %d undefined names" % (len(files), n))
    return 1 if n else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
