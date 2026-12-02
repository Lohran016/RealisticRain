#!/usr/bin/env python3
"""Checks the panel's translations (src/ui/i18n_table.cpp and its i18n_rows_*.inc).

Every text of the panel is written in place as Tr("pt-BR", "English") or sits in the English tables of panel_fields.cpp.
The other languages are looked up by the English text, so this script
  - extracts the English text of every Tr() pair, of the descriptor tables (panel_fields.cpp) and of the Page table,
  - reports English keys with no row in the table, rows no longer used by any text,
  - reports rows with an empty column, and placeholder / ImGui-id mismatches between the English text and each translation,
  - reports Tr() calls whose arguments are not string literals (they cannot be checked: listed for review).
Exit status is 0 when nothing is missing, unused or mismatched.

Usage: python tools/i18n_check.py [--dump FILE.json]   (--dump writes the extracted pairs, for translators)
"""
import glob
import json
import os
import re
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
UI = os.path.join(ROOT, "src", "ui")
LANGS = ["ru", "zh", "ja", "es", "pl", "de", "tr", "ko", "it"]

ESC = {"n": "\n", "t": "\t", "r": "\r", "\\": "\\", '"': '"', "'": "'", "0": "\0", "a": "\a"}


def lex(src):
    """Tokens: ('s', text) string literal, ('i', ident), ('p', punct)."""
    toks = []
    i, n = 0, len(src)
    while i < n:
        c = src[i]
        if c.isspace():
            i += 1
        elif src.startswith("//", i):
            j = src.find("\n", i)
            i = n if j < 0 else j
        elif src.startswith("/*", i):
            j = src.find("*/", i + 2)
            i = n if j < 0 else j + 2
        elif c == '"':
            j = i + 1
            out = []
            while src[j] != '"':
                if src[j] == "\\":
                    e = src[j + 1]
                    out.append(ESC.get(e, e))
                    j += 2
                else:
                    out.append(src[j])
                    j += 1
            toks.append(("s", "".join(out)))
            i = j + 1
        elif c == "'":
            j = i + 1
            while src[j] != "'":
                j += 2 if src[j] == "\\" else 1
            toks.append(("c", src[i:j + 1]))
            i = j + 1
        elif c.isalpha() or c == "_":
            j = i
            while j < n and (src[j].isalnum() or src[j] == "_"):
                j += 1
            toks.append(("i", src[i:j]))
            i = j
        elif c.isdigit():
            j = i
            while j < n and (src[j].isalnum() or src[j] in "._"):
                j += 1
            toks.append(("n", src[i:j]))
            i = j
        else:
            toks.append(("p", c))
            i += 1
    return toks


def split_args(toks, k):
    """toks[k] is '(' or '{': returns (list of argument token lists, index after the closer)."""
    openers = {"(": ")", "{": "}", "[": "]"}
    depth = 0
    args, cur = [], []
    i = k
    while i < len(toks):
        t = toks[i]
        if t[0] == "p" and t[1] in openers:
            depth += 1
            if depth > 1:
                cur.append(t)
        elif t[0] == "p" and t[1] in ")}]":
            depth -= 1
            if depth == 0:
                args.append(cur)
                return args, i + 1
            cur.append(t)
        elif t[0] == "p" and t[1] == "," and depth == 1:
            args.append(cur)
            cur = []
        else:
            cur.append(t)
        i += 1
    return args, i


def lit(arg):
    """The concatenated literal of an argument made only of string literals, else None."""
    if arg and all(t[0] == "s" for t in arg):
        return "".join(t[1] for t in arg)
    return None


def read(path):
    with open(path, "r", encoding="utf-8", newline="") as f:
        return f.read()


def extract_uses():
    """Returns (english texts {en: [where]}, dynamic uses [where])."""
    uses, dynamic = {}, []

    def add(en, where):
        uses.setdefault(en, []).append(where)

    for path in sorted(glob.glob(os.path.join(UI, "*.cpp")) + glob.glob(os.path.join(UI, "*.h"))):
        base = os.path.basename(path)
        if base.startswith("i18n"):
            continue
        toks = lex(read(path))
        for k, t in enumerate(toks):
            if t[0] == "i" and t[1] == "Tr" and k + 1 < len(toks) and toks[k + 1] == ("p", "(") and (k == 0 or toks[k - 1] not in (("p", "."), ("p", ">"))):
                args, _ = split_args(toks, k + 1)
                if len(args) != 2:
                    continue
                pt, en = lit(args[0]), lit(args[1])
                where = f"{base}"
                if en is None or pt is None:
                    if base == "panel_fields.cpp" or (args[0] and args[0][0] == ("i", "kPt")) or (args[0] and args[0][0] == ("i", "f")):
                        continue  # the descriptor tables and the compass arrays are read separately below
                    dynamic.append(where + ": Tr(" + " ".join(x[1] for x in args[0][:4]) + " , " + " ".join(x[1] for x in args[1][:4]) + ")")
                else:
                    add(en, where)
    # Descriptor tables of panel_fields.cpp: the English columns.
    path = os.path.join(UI, "panel_fields.cpp")
    toks = lex(read(path))
    for k, t in enumerate(toks):
        if t[0] == "i" and re.fullmatch(r"k\w+En", t[1]) and k > 0:
            # constexpr TextEn kFloatsEn[] = { ... };
            m = k + 1
            while m < len(toks) and toks[m] != ("p", "{"):
                if toks[m] == ("p", ";"):
                    break
                m += 1
            if m >= len(toks) or toks[m] != ("p", "{") or toks[m - 1] != ("p", "="):
                continue
            rows, _ = split_args(toks, m)
            is_labels = t[1].endswith("LabelsEn")
            for row in rows:
                if is_labels:
                    s = lit(row)
                    if s:
                        add(s, "panel_fields.cpp " + t[1])
                    continue
                if not row or row[0] != ("p", "{"):
                    continue
                cols, _ = split_args(row, 0)
                for idx, col in enumerate(cols):
                    if idx < 2:
                        continue
                    s = lit(col)
                    if s:
                        add(s, "panel_fields.cpp " + t[1])
    # The units of the float descriptors ("s", "m/s", ...): shown through Tr(unit, unit).
    toks_f = lex(read(os.path.join(UI, "panel_fields.cpp")))
    for k, t in enumerate(toks_f):
        if t == ("i", "kFloats") and k + 4 < len(toks_f) and toks_f[k + 1] == ("p", "[") and toks_f[k + 3] == ("p", "=") and toks_f[k + 4] == ("p", "{"):
            rows, _ = split_args(toks_f, k + 4)
            for row in rows:
                if row and row[0] == ("p", "{"):
                    cols, _ = split_args(row, 0)
                    if len(cols) > 7 and lit(cols[7]):
                        add(lit(cols[7]), "panel_fields.cpp unit")
    # The English arrays of panel.cpp (compass names): kEn[] = {...} next to a Portuguese kPt[], read through Tr(kPt[i], kEn[i]).
    toks = lex(read(os.path.join(UI, "panel.cpp")))
    for k, t in enumerate(toks):
        if t == ("i", "kEn") and k + 3 < len(toks) and toks[k + 1] == ("p", "[") and toks[k + 3] == ("p", "=") and toks[k + 4] == ("p", "{"):
            items, _ = split_args(toks, k + 4)
            for item in items:
                s = lit(item)
                if s:
                    add(s, "panel.cpp kEn")
    # Page table of panel.cpp: {"id", "pt", "en", draw}
    toks = lex(read(os.path.join(UI, "panel.cpp")))
    for k, t in enumerate(toks):
        if t[0] == "p" and t[1] == "{" and k + 6 < len(toks):
            if toks[k + 1][0] == "s" and toks[k + 2] == ("p", ",") and toks[k + 3][0] == "s" and toks[k + 4] == ("p", ",") and \
                    toks[k + 5][0] == "s" and toks[k + 6] == ("p", ",") and k + 7 < len(toks) and toks[k + 7][0] == "i" and \
                    toks[k + 7][1].startswith("Page") and toks[k - 1] in (("p", ","), ("p", "{")):
                add(toks[k + 5][1], "panel.cpp Page")
    return uses, dynamic


def load_table():
    rows = []
    for path in sorted(glob.glob(os.path.join(UI, "i18n_rows_*.inc"))):
        toks = lex(read(path))
        k = 0
        while k < len(toks):
            if toks[k] == ("p", "{"):
                cols, k = split_args(toks, k)
                lits = [lit(c) for c in cols]
                rows.append((os.path.basename(path), lits))
            else:
                k += 1
    return rows


# (a Windows variable written between percent signs - %USERPROFILE% - is text, not a conversion: it is matched first and left out)
PH = re.compile(r"%[A-Z_]{2,}%|%%|%[-+ 0#]*\d*(?:\.\d+)?(?:hh|h|ll|l|z|j|t|L|I64)?[diouxXeEfFgGaAcspn]|\{\{|\}\}|\{[^{}]*\}")
ENV_NAME = re.compile(r"%[A-Z_]{2,}%")


def placeholders(s):
    out = []
    for m in PH.finditer(s):
        g = m.group(0)
        if g in ("%%", "{{", "}}") or ENV_NAME.fullmatch(g):
            continue
        if g.startswith("{"):
            out.append("{" + g[1:-1] + "}")
        else:
            out.append(re.sub(r"[hlzjtLI64]+(?=[diouxXeEfFgGaAcspn]$)", "", g))
    return out


def id_suffix(s):
    m = re.search(r"##.*$", s)
    return m.group(0) if m else ""


def main():
    uses, dynamic = extract_uses()
    rows = load_table()
    problems = 0
    table = {}
    for src, lits in rows:
        if len(lits) == 8:  # a row written before Korean existed: no Korean column (the panel falls back to English)
            lits = lits + [""]
        if len(lits) == 9:  # a row written before Italian existed (2026-11-18): no Italian column (English in Italian)
            lits = lits + [""]
        if len(lits) != 10 or any(x is None for x in lits):
            print(f"BAD ROW in {src}: {lits[:1]}")
            problems += 1
            continue
        if lits[0] in table:
            print(f"DUPLICATE key: {lits[0][:70]!r}")
            problems += 1
        table[lits[0]] = lits[1:]

    if "--dump" in sys.argv:
        out = sys.argv[sys.argv.index("--dump") + 1]
        with open(out, "w", encoding="utf-8") as f:
            json.dump([{"en": k, "where": v[0]} for k, v in uses.items()], f, ensure_ascii=False, indent=0)
        print(f"{len(uses)} English texts written to {out}")

    missing = [k for k in uses if k not in table and k.strip()]
    unused = [k for k in table if k not in uses]
    for k in missing:
        print(f"MISSING  {uses[k][0]}: {k[:90]!r}")
    for k in unused:
        print(f"UNUSED   {k[:90]!r}")
    for k, tr in table.items():
        ph = placeholders(k)
        for lang, t in zip(LANGS, tr):
            if not t.strip():
                if lang in ("ko", "it"):  # Korean and Italian may be absent (English fallback): reported, not counted
                    print(f"NO-{lang.upper()}    [{lang}] {k[:70]!r}")
                    continue
                print(f"EMPTY    [{lang}] {k[:70]!r}")
                problems += 1
                continue
            if placeholders(t) != ph:
                print(f"PLACEHOLDERS [{lang}] {k[:60]!r}: {ph} vs {placeholders(t)}")
                problems += 1
            if id_suffix(t) != id_suffix(k):
                print(f"ID SUFFIX [{lang}] {k[:60]!r}")
                problems += 1
            # (2026-11-16: a Turkish row had "\\n" - a backslash and an n on the screen - where the English has a line break)
            if t.count("\n") != k.count("\n") or t.count("\\") != k.count("\\"):
                print(f"LINES    [{lang}] {k[:60]!r}: {k.count(chr(10))} line breaks / {k.count(chr(92))} backslashes vs "
                      f"{t.count(chr(10))} / {t.count(chr(92))}")
                problems += 1
    for d in dynamic:
        print(f"DYNAMIC  {d}")
    problems += len(missing) + len(unused)
    print(f"{len(uses)} English texts, {len(table)} table rows, {len(missing)} missing, {len(unused)} unused, {len(dynamic)} dynamic Tr() calls (review by hand)")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
