#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 SoKnob contributors
# SPDX-License-Identifier: Apache-2.0
"""Sprachdateien (gettext-Format .po) pflegen und in C übersetzen – für den Kern und jede App.

Jeder Teil hat seinen eigenen Katalog: der Kern in knobcore/lang, eine App in ihrem lang/-Ordner.
Beim Bauen werden alle Kataloge einer Sprache zu einer Tabelle zusammengeführt.

  i18n.py update --lang DIR --name NAME --src DIR… [--base DIR…]
        Texte aus den Quellordnern sammeln: DIR/NAME.pot neu schreiben und neue Texte in alle
        Sprachdateien DIR/xx.po übernehmen (leer). Texte, die schon ein Basiskatalog (--base, z. B. der
        des Kerns) enthält, bleiben dort und fehlen hier.
  i18n.py check  (Argumente wie update)  wie im Build prüfen, ohne etwas zu schreiben
  i18n.py gen OUT.c PO…                  C-Tabellen erzeugen (ruft CMake beim Bauen auf)
  i18n.py core update|check              nur den Katalog des Kerns (knobcore/lang)

Quelltext ist Deutsch: Jeder sichtbare Text steht im Code als TR("…") oder N_("…"). Eine Sprachdatei
lang/xx.po enthält je Text msgid (deutsch) und msgstr (Übersetzung); leer = deutsch lassen.
Platzhalter (%d, %s …) müssen in der Übersetzung gleich bleiben, sonst bricht der Build ab –
ein falscher Platzhalter könnte das Gerät sonst zum Absturz bringen.
Nur Standardbibliothek, damit es im ESP-IDF- und im Simulator-Build ohne Zusatzpakete läuft.
"""
from __future__ import annotations

import os
import re
import sys
from pathlib import Path

import argparse

KC = Path(__file__).resolve().parent.parent  # knobcore/
CORE_LANG = KC / "lang"
CORE_SOURCES = [KC / d for d in ("ui", "setup", "i18n")]
MARK = re.compile(r'(?<![A-Za-z0-9_])(?:TR|N_)\("((?:[^"\\]|\\.)*)"\)')
FMT = re.compile(r"%[-+ #0-9.]*[hlz]*([a-zA-Z%])")


def c_unescape(s: str) -> str:
    return re.sub(r'\\(.)', lambda m: {"n": "\n", "t": "\t"}.get(m.group(1), m.group(1)), s)


def c_escape(s: str) -> str:
    return s.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n").replace("\t", "\\t")


def conversions(s: str) -> list[str]:
    return [c for c in FMT.findall(s) if c != "%"]


def extract(sources: list[Path], root: Path) -> dict[str, list[str]]:
    """Alle markierten Texte mit Fundstellen (Dateien relativ zu root), sortiert."""
    found: dict[str, list[str]] = {}
    for d in sources:
        for f in sorted(d.glob("*.c")):
            for line in f.read_text(encoding="utf-8").splitlines():
                for m in MARK.finditer(line):
                    refs = found.setdefault(c_unescape(m.group(1)), [])
                    ref = str(f.resolve().relative_to(root))  # nur die Datei: Zeilennummern würden jede Änderung durchreichen
                    if ref not in refs:
                        refs.append(ref)
    return dict(sorted(found.items(), key=lambda kv: kv[0].lower()))


def parse_po(path: Path) -> tuple[dict[str, str], dict[str, str]]:
    """Liefert (Kopffelder, Einträge msgid → msgstr). Versteht einfache und mehrzeilige Strings."""
    entries: dict[str, str] = {}
    cur: dict[str, str] = {}
    key = None
    key_old = None

    def flush():
        if "msgid" in cur:
            entries[cur["msgid"]] = cur.get("msgstr", "")
        cur.clear()

    obsolete: dict[str, str] = {}
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        m = re.match(r'#~\s*(msgid|msgstr)\s+"(.*)"$', line)  # nicht mehr benutzt, aufbewahrt
        if m:
            if m.group(1) == "msgid":
                key_old = c_unescape(m.group(2))
            elif key_old is not None:
                obsolete[key_old] = c_unescape(m.group(2))
            continue
        if not line or line.startswith("#"):
            if not line and cur.get("msgstr") is not None:
                flush()
            continue
        m = re.match(r'(msgid|msgstr)\s+"(.*)"$', line)
        if m:
            if m.group(1) == "msgid" and "msgid" in cur:
                flush()
            key = m.group(1)
            cur[key] = c_unescape(m.group(2))
        elif line.startswith('"') and key:
            cur[key] += c_unescape(line[1:-1])
    flush()
    for k, v in obsolete.items():  # Aufbewahrtes zählt nur, solange der Text nicht wieder im Code steht
        entries.setdefault(k, v)
    header = {}
    for hl in entries.pop("", "").split("\n"):
        if ":" in hl:
            k, v = hl.split(":", 1)
            header[k.strip()] = v.strip()
    return header, entries


def po_string(key: str, s: str) -> str:
    return f'{key} "{c_escape(s)}"'


def write_po(path: Path, header: dict[str, str], strings: dict[str, list[str]], old: dict[str, str]):
    out = ['# Sprachdatei. Übersetzungen in msgstr eintragen; leer = deutscher Text.',
           '# Platzhalter wie %d und %s unverändert und in gleicher Reihenfolge übernehmen.',
           'msgid ""', 'msgstr ""']
    out += [f'"{c_escape(k)}: {v}\\n"' for k, v in header.items()]
    for s, refs in strings.items():
        out.append("")
        out.append("#: " + " ".join(refs[:4]))
        out.append(po_string("msgid", s))
        out.append(po_string("msgstr", old.get(s, "")))
    obsolete = [s for s in old if s not in strings and old[s]]
    for s in obsolete:  # nicht mehr benutzt: als Kommentar behalten, damit nichts verloren geht
        out += ["", f'#~ msgid "{c_escape(s)}"', f'#~ msgstr "{c_escape(old[s])}"']
    path.write_text("\n".join(out) + "\n", encoding="utf-8")


def problems(path: Path, strings: dict[str, list[str]] | None) -> tuple[list[str], list[str]]:
    """(Fehler, Hinweise) einer Sprachdatei. Fehler brechen den Build ab."""
    header, entries = parse_po(path)
    errors, notes = [], []
    if not header.get("Language") or not header.get("X-Language-Name"):
        errors.append(f"{path.name}: Kopf braucht 'Language' und 'X-Language-Name'")
    for src, tr in entries.items():
        if tr and conversions(src) != conversions(tr):
            errors.append(f'{path.name}: Platzhalter weichen ab: "{src}" → "{tr}"')
    if strings is not None:
        missing = [s for s in strings if not entries.get(s)]
        if missing:
            notes.append(f"{path.name}: {len(missing)} Texte noch nicht übersetzt (bleiben deutsch)")
    return errors, notes


def gen(out: Path, pos: list[Path]):
    merged: dict[str, tuple[str, dict[str, str]]] = {}  # Sprache → (Name, Einträge aller Kataloge)
    for p in pos:
        errors, _ = problems(p, None)
        if errors:
            sys.exit("\n".join(errors))
        header, entries = parse_po(p)
        name, all_entries = merged.setdefault(header["Language"], (header["X-Language-Name"], {}))
        for k, v in entries.items():
            if v:
                all_entries.setdefault(k, v)
    packs = [(code, name, entries) for code, (name, entries) in sorted(merged.items())]
    lines = ["/* Erzeugt von knobcore/tools/i18n.py aus den Sprachdateien (xx.po) – nicht von Hand ändern. */",
             '#include "sk_i18n.h"', ""]
    names = []
    for code, name, entries in packs:
        ident = "LANG_" + re.sub(r"\W", "_", code).upper()
        lines.append(f"static const sk_tr_entry_t {ident}_ENTRIES[] = {{")
        lines += [f'    {{"{c_escape(k)}", "{c_escape(v)}"}},' for k, v in sorted(entries.items())]
        if not entries:
            lines.append("    {NULL, NULL},")
        lines.append("};")
        lines.append(f'static const sk_lang_pack_t {ident} = {{"{code}", "{c_escape(name)}", {ident}_ENTRIES, '
                     f"{len(entries)}}};")
        lines.append("")
        names.append(ident)
    lines.append("const sk_lang_pack_t *const sk_lang_packs[] = {" + ", ".join("&" + n for n in names) + "};")
    lines.append(f"const int sk_lang_pack_count = {len(names)};")
    out.parent.mkdir(parents=True, exist_ok=True)
    text = "\n".join(lines) + "\n"
    if not out.exists() or out.read_text(encoding="utf-8") != text:
        out.write_text(text, encoding="utf-8")


def catalog(cmd: str, lang: Path, name: str, sources: list[Path], base: list[Path], root: Path | None = None) -> int:
    """Einen Katalog aktualisieren (update) oder prüfen (check). Fundstellen relativ zu root (Vorgabe: der
    gemeinsame Ordner von Katalog und Quellen)."""
    if root is None:
        root = Path(os.path.commonpath([lang.resolve().parent] + [s.resolve() for s in sources]))
    root = root.resolve()
    strings = extract(sources, root)
    for b in base:  # Texte eines Basiskatalogs (Kern) gehören dorthin
        bpot = sorted(b.glob("*.pot"))
        known = parse_po(bpot[0])[1] if bpot else {}
        strings = {k: v for k, v in strings.items() if k not in known}
    pos = sorted(lang.glob("*.po"))
    if cmd == "update":
        pot_header = {"Project-Id-Version": name, "Content-Type": "text/plain; charset=UTF-8",
                      "Language": "", "X-Language-Name": ""}
        write_po(lang / f"{name.lower()}.pot", pot_header, strings, {})
        for p in pos:
            header, entries = parse_po(p)
            write_po(p, header, strings, entries)
        print(f"{name}: {len(strings)} Texte, {len(pos)} Sprachdateien aktualisiert")
    failed = False
    for p in pos:
        errors, notes = problems(p, strings)
        for m in errors + notes:
            print(f"{name}: {m}")
        failed |= bool(errors)
    return 1 if failed else 0


def main(argv: list[str]) -> int:
    cmd = argv[1] if len(argv) > 1 else "check"
    if cmd == "gen":
        gen(Path(argv[2]), list(dict.fromkeys(Path(p).resolve() for p in argv[3:] if p)))  # ohne Doppelte
        return 0
    if cmd == "core":
        return catalog(argv[2] if len(argv) > 2 else "check", CORE_LANG, "KnobCore", CORE_SOURCES, [])
    ap = argparse.ArgumentParser(prog="i18n.py")
    ap.add_argument("cmd", choices=["update", "check"])
    ap.add_argument("--lang", type=Path, required=True)
    ap.add_argument("--name", required=True)
    ap.add_argument("--src", type=Path, nargs="+", required=True)
    ap.add_argument("--base", type=Path, nargs="*", default=[])
    ap.add_argument("--root", type=Path, help="Fundstellen relativ zu diesem Ordner")
    a = ap.parse_args(argv[1:])
    return catalog(a.cmd, a.lang, a.name, a.src, a.base, a.root)


if __name__ == "__main__":
    sys.exit(main(sys.argv))
