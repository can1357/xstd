#!/usr/bin/env python3
"""Generates C++ headers for terminal text, General_Category and Script.

Fetches UCD data files (cached in scripts/ucd/), packs per-codepoint
properties into one byte, and emits a deduplicated two-level trie.

Packed byte layout (shared with includes/xstd/grapheme.hpp):
  bits 0..=3  grapheme cluster break class (CB_*)
  bits 4..=5  standalone cell width per kitty's rules (0, 1 or 2)
  bit  6      Extended_Pictographic (UAX #29 GB11)
  bit  7      InCB=Extend (UAX #29 GB9c)

Run: uv run scripts/gen_unicode_props.py
"""

import os
import re
import struct
import urllib.request

UCD = "https://www.unicode.org/Public/UCD/latest/"
# Paths within a Unicode release root. `None` as a version means "latest".
FILES = {
    "UnicodeData.txt": "ucd/UnicodeData.txt",
    "EastAsianWidth.txt": "ucd/EastAsianWidth.txt",
    "GraphemeBreakProperty.txt": "ucd/auxiliary/GraphemeBreakProperty.txt",
    "DerivedCoreProperties.txt": "ucd/DerivedCoreProperties.txt",
    "emoji-data.txt": "ucd/emoji/emoji-data.txt",
    "emoji-sequences.txt": "emoji/emoji-sequences.txt",
    "PropList.txt": "ucd/PropList.txt",
    "Scripts.txt": "ucd/Scripts.txt",
}

# `General_Category`/`Script` tables are additionally emitted for this older
# release, because consumers that must byte-match a regex engine or tokenizer
# built against it cannot use the newest assignments. See `unicode.hpp`.
UCD_PINNED = "16.0.0"

HERE = os.path.dirname(os.path.abspath(__file__))
CACHE = os.path.join(HERE, "ucd")
OUT = os.path.join(HERE, "..", "includes", "xstd", "utf")

NUM_CP = 0x110000

# Grapheme cluster break classes; InCB Linker/Consonant folded in as variants
# of their break class so GB9c costs no extra bits.
CB = {
    "Other": 0,
    "CR": 1,
    "LF": 2,
    "Control": 3,
    "Extend": 4,
    "ExtendInCbLinker": 5,
    "ZWJ": 6,
    "Regional_Indicator": 7,
    "Prepend": 8,
    "SpacingMark": 9,
    "L": 10,
    "V": 11,
    "T": 12,
    "LV": 13,
    "LVT": 14,
    "OtherInCbConsonant": 15,
}

WIDTH_SHIFT = 4
EPIC_BIT = 1 << 6
INCB_EXTEND_BIT = 1 << 7

# General_Category values in UAX #44 table order. This is the discriminant
# contract with the `unicode_category` enum in includes/xstd/unicode.hpp.
GC = [
    "Lu", "Ll", "Lt", "Lm", "Lo",
    "Mn", "Mc", "Me",
    "Nd", "Nl", "No",
    "Pc", "Pd", "Ps", "Pe", "Pi", "Pf", "Po",
    "Sm", "Sc", "Sk", "So",
    "Zs", "Zl", "Zp",
    "Cc", "Cf", "Cs", "Co", "Cn",
]
# UCD word layout: bits 0..=4 general-category index, bits 5.. script index.
SCRIPT_SHIFT = 5


def fetch(name: str, version: str | None = None) -> list[str]:
    """Read a UCD data file, downloading it into the cache on first use.

    `version` is a release like `"16.0.0"`; `None` reads the `latest` tree,
    whose cache lives directly in `scripts/ucd/`.
    """
    base = UCD if version is None else f"https://www.unicode.org/Public/{version}/"
    cache = CACHE if version is None else os.path.join(CACHE, version)
    os.makedirs(cache, exist_ok=True)
    path = os.path.join(cache, name)
    if not os.path.exists(path):
        print(f"fetching {base + FILES[name]}")
        urllib.request.urlretrieve(base + FILES[name], path)
    with open(path, encoding="utf-8") as f:
        return f.readlines()


def parse_ranges(lines: list[str], prop_field: int = 1):
    """Yields (lo, hi, value) from `XXXX[..YYYY] ; value` data lines."""
    for line in lines:
        body = line.split("#", 1)[0].strip()
        if not body:
            continue
        fields = [f.strip() for f in body.split(";")]
        if len(fields) <= prop_field:
            continue
        cps = fields[0]
        if ".." in cps:
            lo, hi = (int(x, 16) for x in cps.split(".."))
        else:
            lo = hi = int(cps, 16)
        yield lo, hi, fields[prop_field]


def parse_missing(lines: list[str]):
    """Yields (lo, hi, value) from `# @missing: XXXX..YYYY; value` lines."""
    for line in lines:
        m = re.match(r"#\s*@missing:\s*([0-9A-F]+)\.\.([0-9A-F]+);\s*([^;]+)", line)
        if m:
            yield int(m.group(1), 16), int(m.group(2), 16), m.group(3).strip()


def unicode_version(lines: list[str]) -> tuple[int, int, int]:
    m = re.search(r"-(\d+)\.(\d+)\.(\d+)\.txt", lines[0])
    assert m, "no version in header"
    return tuple(int(g) for g in m.groups())


def load_categories(version: str | None = None) -> list[str]:
    cats = ["Cn"] * NUM_CP
    lines = fetch("UnicodeData.txt", version)
    first = None
    for line in lines:
        fields = line.split(";")
        cp, name, cat = int(fields[0], 16), fields[1], fields[2]
        if name.endswith(", First>"):
            first = cp
        elif name.endswith(", Last>"):
            assert first is not None
            for c in range(first, cp + 1):
                cats[c] = cat
            first = None
        else:
            cats[cp] = cat
    return cats


def load_ranged(
    name: str, prop_field: int = 1, default=None, version: str | None = None
) -> list:
    values = [default] * NUM_CP
    lines = fetch(name, version)
    # @missing defaults first (later data lines override).
    for lo, hi, v in parse_missing(lines):
        for cp in range(lo, min(hi, NUM_CP - 1) + 1):
            values[cp] = v
    for lo, hi, v in parse_ranges(lines, prop_field):
        for cp in range(lo, hi + 1):
            values[cp] = v
    return values


def load_set(name: str, prop: str, prop_field: int = 1) -> set[int]:
    out = set()
    for lo, hi, v in parse_ranges(fetch(name), prop_field):
        if v == prop:
            out.update(range(lo, hi + 1))
    return out


def load_emoji_sequences() -> tuple[set[int], set[int]]:
    """Wide emoji and emoji presentation bases from emoji-sequences.txt.

    Wide: `Basic_Emoji` without a `FE0F` in its entry (emoji presentation by
    default), every code point of an `RGI_Emoji_Flag_Sequence` and the
    leading code point of every `RGI_Emoji_Tag_Sequence` and
    `RGI_Emoji_Modifier_Sequence`. Presentation bases: all of those plus the
    `Basic_Emoji` that need `FE0F` and the keycap bases, i.e. every code point
    a variation selector can switch between text and emoji presentation.
    """
    wide, bases = set(), set()
    for line in fetch("emoji-sequences.txt"):
        body = line.split("#", 1)[0].strip()
        if not body:
            continue
        seq, kind = (f.strip() for f in body.split(";")[:2])
        parts = seq.split()
        if ".." in parts[0]:
            lo, hi = (int(x, 16) for x in parts[0].split(".."))
            first = set(range(lo, hi + 1))
        else:
            first = {int(parts[0], 16)}
        if kind == "Basic_Emoji":
            if len(parts) == 1:
                wide |= first
        elif kind == "RGI_Emoji_Flag_Sequence":
            first = {int(p, 16) for p in parts}
            wide |= first
        elif kind in ("RGI_Emoji_Tag_Sequence", "RGI_Emoji_Modifier_Sequence"):
            wide |= first
        elif kind != "Emoji_Keycap_Sequence":
            continue
        bases |= first
    return wide, bases


def load_incb() -> dict[int, str]:
    """InCB from DerivedCoreProperties: `cp ; InCB; Extend|Linker|Consonant`."""
    out = {}
    for line in fetch("DerivedCoreProperties.txt"):
        body = line.split("#", 1)[0].strip()
        if not body:
            continue
        fields = [f.strip() for f in body.split(";")]
        if len(fields) < 3 or fields[1] != "InCB":
            continue
        cps = fields[0]
        if ".." in cps:
            lo, hi = (int(x, 16) for x in cps.split(".."))
        else:
            lo = hi = int(cps, 16)
        for cp in range(lo, hi + 1):
            out[cp] = fields[2]
    return out


def build_props(wide_emoji: set[int]) -> tuple[list[int], tuple[int, int, int]]:
    version = unicode_version(fetch("EastAsianWidth.txt"))
    cats = load_categories()
    eaw = load_ranged("EastAsianWidth.txt", default="N")
    gcb = load_ranged("GraphemeBreakProperty.txt", default="Other")
    incb = load_incb()
    other_ignorable = load_set("PropList.txt", "Other_Default_Ignorable_Code_Point")
    epic = load_set("emoji-data.txt", "Extended_Pictographic")

    props = [0] * NUM_CP
    for cp in range(NUM_CP):
        cat = cats[cp]
        g = gcb[cp]

        # --- grapheme break class -----------------------------------------
        cls = CB.get(g, CB["Other"])
        v = incb.get(cp)
        if v == "Linker":
            assert g == "Extend", f"InCB Linker U+{cp:04X} has GCB {g}"
            cls = CB["ExtendInCbLinker"]
        elif v == "Consonant":
            assert g == "Other", f"InCB Consonant U+{cp:04X} has GCB {g}"
            cls = CB["OtherInCbConsonant"]

        # --- cell width ---------------------------------------------------
        # kitty's rules ("The algorithm for splitting text into cells" in its
        # text sizing protocol), first match wins:
        #   2  regional indicators, East Asian Wide/Fullwidth (the `@missing`
        #      defaults make unassigned CJK ideographs wide) and wide emoji;
        #   0  marks (M*), format characters (Cf),
        #      Other_Default_Ignorable_Code_Point, and the code points kitty
        #      rejects as invalid: controls (Cc), surrogates (Cs) and
        #      noncharacters;
        #   1  everything else, ambiguous, private use and unassigned alike.
        if g == "Regional_Indicator" or eaw[cp] in ("W", "F") or cp in wide_emoji:
            width = 2
        elif (
            cat[0] == "M"
            or cat in ("Cf", "Cc", "Cs")
            or cp in other_ignorable
            or (cp & 0xFFFE) == 0xFFFE
            or 0xFDD0 <= cp <= 0xFDEF
        ):
            width = 0
        else:
            width = 1

        b = cls | (width << WIDTH_SHIFT)
        if cp in epic:
            b |= EPIC_BIT
        if v == "Extend":
            b |= INCB_EXTEND_BIT
        props[cp] = b

    return props, version


BMP_END = 0x10000


def best_trie(astral: list[int], elem_size: int = 1):
    """Two-level trie over the astral planes only; the BMP is direct-indexed.

    `elem_size` is the leaf element width in bytes (u8 props, u16 ucd words).
    """
    best = None
    for shift in (6, 7, 8):
        block = 1 << shift
        blocks: dict[tuple, int] = {}
        stage1 = []
        for i in range(0, len(astral), block):
            key = tuple(astral[i : i + block])
            idx = blocks.setdefault(key, len(blocks))
            stage1.append(idx)
        wide = len(blocks) > 256
        size = len(stage1) * (2 if wide else 1) + len(blocks) * block * elem_size
        if best is None or size < best[0]:
            best = (size, shift, stage1, list(blocks), wide)
    return best


def to_ranges(cps: set[int]) -> list[tuple[int, int]]:
    out = []
    for cp in sorted(cps):
        if out and cp == out[-1][1] + 1:
            out[-1] = (out[-1][0], cp)
        else:
            out.append((cp, cp))
    return out


def build_ucd(version: str | None = None) -> tuple[list[int], list[str]]:
    """Packed General_Category + Script word per codepoint, and the script
    index order (Unknown/Common/Inherited first, then alphabetical)."""
    cats = load_categories(version)
    scripts = load_ranged("Scripts.txt", default="Unknown", version=version)
    order = ["Unknown", "Common", "Inherited"] + sorted(
        set(scripts) - {"Unknown", "Common", "Inherited"}
    )
    assert len(order) <= 256, "script index no longer fits 8 bits"
    sidx = {n: i for i, n in enumerate(order)}
    gidx = {n: i for i, n in enumerate(GC)}
    words = [
        gidx[cats[cp]] | (sidx[scripts[cp]] << SCRIPT_SHIFT) for cp in range(NUM_CP)
    ]
    return words, order


def header(namespace: str, description: str) -> list[str]:
    return [
        "#pragma once",
        "// Generated by scripts/gen_unicode_props.py; do not edit.",
        f"// {description}",
        '#include "../intrinsics.hpp"',
        "#include <array>",
        "#include <cstdint>",
        "",
        f"namespace xstd::impl::utf::{namespace} {{",
    ]


def emit_array(w, name, ty, vals, per_line):
    w(f"\tinline constexpr {ty} {name}[ {len(vals)} ] = {{")
    for i in range(0, len(vals), per_line):
        row = ", ".join(str(x) for x in vals[i : i + per_line])
        w(f"\t\t{row},")
    w("\t};")
    w("")


def emit_lookup(w, fn, values, ty, bmp_name, default, filename):
    word = ty == "uint16_t"
    bmp = struct.pack(f"<{BMP_END}H", *values[:BMP_END]) if word else bytes(values[:BMP_END])
    size, shift, stage1, blocks, wide = best_trie(values[BMP_END:], elem_size=2 if word else 1)
    leaves = [v for block in blocks for v in block]
    idx_ty = "uint16_t" if wide else "uint8_t"
    block_size = 1 << shift

    w("\t// Direct-indexed BMP data" + (" (little-endian words)." if word else "."))
    w("\t//")
    emit_array(w, bmp_name, "uint8_t", bmp, 24)
    emit_array(w, "STAGE1", idx_ty, stage1, 24)
    emit_array(w, "LEAVES", ty, leaves, 16 if word else 24)

    w("\t// One direct load for the BMP, a two-level trie for the astral planes.")
    w("\t//")
    w(f"\tFORCE_INLINE inline constexpr {ty} {fn}( uint32_t cp ) noexcept {{")
    w("\t\tif ( cp < 0x10000 ) {")
    if word:
        w("\t\t\tconst auto i = cp * 2;")
        w(f"\t\t\treturn uint16_t( {bmp_name}[ i ] | ( uint16_t( {bmp_name}[ i + 1 ] ) << 8 ) );")
    else:
        w(f"\t\t\treturn {bmp_name}[ cp ];")
    w("\t\t}")
    w(f"\t\tif ( cp >= 0x110000 ) return {default};")
    w("\t\tconst auto astral = cp - 0x10000;")
    w(f"\t\tconst auto block = std::size_t( STAGE1[ astral >> {shift} ] );")
    w("\t\t// Every STAGE1 entry indexes a whole LEAVES block.")
    w("\t\t//")
    w("\t\tif ( !std::is_constant_evaluated() )")
    w(f"\t\t\tassume( block * {block_size} + 0x{block_size - 1:x} < sizeof( LEAVES ) / sizeof( LEAVES[ 0 ] ) );")
    w(f"\t\treturn LEAVES[ block * {block_size} + ( astral & 0x{block_size - 1:x} ) ];")
    w("\t}")

    print(
        f"{filename}: {len(bmp)} bytes direct BMP + astral trie "
        f"(block {block_size}, {len(blocks)} unique blocks, {idx_ty} stage1, {size} bytes)"
    )


def emit_props(props: list[int], version, epb: list[tuple[int, int]], filename: str) -> str:
    lines = header("props", "Packed grapheme break and terminal width properties from UCD %d.%d.%d." % version)
    w = lines.append
    w("\t// Unicode version of the generated property tables.")
    w("\t//")
    w("\tinline constexpr std::array<uint8_t, 3> UNICODE_VERSION = { %d, %d, %d };" % version)
    w("")
    w("\t// Grapheme cluster break classes (bits 0..=3 of a props byte).")
    w("\t//")
    names = {
        "Regional_Indicator": "CB_RI",
        "ExtendInCbLinker": "CB_EXTEND_INCB_LINKER",
        "OtherInCbConsonant": "CB_OTHER_INCB_CONSONANT",
        "SpacingMark": "CB_SPACING_MARK",
    }
    for name, val in sorted(CB.items(), key=lambda kv: kv[1]):
        w(f"\tinline constexpr uint8_t {names.get(name, 'CB_' + name.upper())} = {val};")
    w("")
    w("\tinline constexpr uint8_t CB_MASK = 0x0f;")
    w(f"\tinline constexpr uint8_t WIDTH_SHIFT = {WIDTH_SHIFT};")
    w(f"\tinline constexpr uint8_t EPIC_BIT = 0x{EPIC_BIT:02x};")
    w(f"\tinline constexpr uint8_t INCB_EXTEND_BIT = 0x{INCB_EXTEND_BIT:02x};")
    w("")
    w("\t// Codepoints outside the Unicode range: break class Other, width 1.")
    w("\t//")
    w(f"\tinline constexpr uint8_t DEFAULT_PROPS = 0x{1 << WIDTH_SHIFT:02x};")
    w("")

    emit_lookup(w, "props", props, "uint8_t", "PROPS_BMP", "DEFAULT_PROPS", filename)
    w("")
    w("\t// Sorted emoji presentation base ranges (inclusive).")
    w("\t//")
    w("\tstruct emoji_range { uint32_t lo, hi; };")
    w(f"\tinline constexpr std::array<emoji_range, {len(epb)}> EMOJI_PRESENTATION_BASE = {{{{")
    for i in range(0, len(epb), 4):
        row = ", ".join(f"{{ 0x{lo:x}, 0x{hi:x} }}" for lo, hi in epb[i : i + 4])
        w(f"\t\t{row},")
    w("\t}};")
    w("")
    w("\t// True when a variation selector switches cp between text and emoji")
    w("\t// presentation: basic emoji and keycap, flag, tag and modifier bases.")
    w("\t//")
    w("\tconstexpr bool is_emoji_presentation_base( uint32_t cp ) noexcept {")
    w(f"\t\tif ( cp < 0x{epb[0][0]:x} || cp > 0x{epb[-1][1]:x} ) return false;")
    w("\t\tdecltype( EMOJI_PRESENTATION_BASE.size() ) base = 0;")
    w("\t\t// Keep the rightmost range start at or below cp without an early exit.")
    w("\t\tfor ( auto size = EMOJI_PRESENTATION_BASE.size(); size > 1; ) {")
    w("\t\t\tconst auto half = size / 2;")
    w("\t\t\tconst auto mid = base + half;")
    w("\t\t\tconst bool before = cp < EMOJI_PRESENTATION_BASE[ mid ].lo;")
    w("#if __has_builtin( __builtin_unpredictable )")
    w("\t\t\tif ( !std::is_constant_evaluated() )")
    w("\t\t\t\tbase = __builtin_unpredictable( before ) ? base : mid;")
    w("\t\t\telse")
    w("#endif")
    w("\t\t\t\tbase = before ? base : mid;")
    w("\t\t\tsize -= half;")
    w("\t\t}")
    w("\t\tconst auto& [ lo, hi ] = EMOJI_PRESENTATION_BASE[ base ];")
    w("\t\treturn cp >= lo && cp <= hi;")
    w("\t}")
    w("}")
    return "\n".join(lines) + "\n"


def emit_ucd(words: list[int], order: list[str], version, filename: str) -> str:
    lines = header(f"ucd::v{version[0]}", "Per-codepoint General_Category and Script from UCD %d.%d.%d." % version)
    w = lines.append
    w("\t// Script property values (UAX #24); values not yet encoded map to unknown.")
    w("\t//")
    w("\tenum class script : uint8_t {")
    for i, name in enumerate(order):
        w(f"\t\t{name.lower()} = {i}, // {name}")
    w("\t};")
    w("")
    w("\t// Script of each packed script index, padded to 256 with unknown.")
    w("\t//")
    w("\tinline constexpr script SCRIPT_BY_INDEX[ 256 ] = {")
    padded = [n.lower() for n in order] + ["unknown"] * (256 - len(order))
    for i in range(0, 256, 4):
        w("\t\t" + ", ".join(f"script::{n}" for n in padded[i : i + 4]) + ",")
    w("\t};")
    w("")
    w("\t// Unicode version of these General_Category and Script tables.")
    w("\t//")
    w("\tinline constexpr std::array<uint8_t, 3> UCD_VERSION = { %d, %d, %d };" % version)
    w("")
    w("\t// The low five bits hold General_Category (UAX #44 order), and the rest")
    w("\t// index SCRIPT_BY_INDEX. Out-of-range values are unassigned and unknown.")
    w("\t//")
    w(f"\tinline constexpr uint8_t SCRIPT_SHIFT = {SCRIPT_SHIFT};")
    w(f"\tinline constexpr uint16_t DEFAULT_WORD = {GC.index('Cn')};")
    w("")
    emit_lookup(w, "word", words, "uint16_t", "UCD_BMP", "DEFAULT_WORD", filename)
    w("}")
    return "\n".join(lines) + "\n"


def main():
    os.makedirs(OUT, exist_ok=True)
    wide_emoji, bases = load_emoji_sequences()
    props, version = build_props(wide_emoji)
    filename = "props_data.hpp"
    with open(os.path.join(OUT, filename), "w", encoding="utf-8", newline="\n") as f:
        f.write(emit_props(props, version, to_ranges(bases), filename))

    pinned_version = unicode_version(fetch("Scripts.txt", UCD_PINNED))
    for release, ver in ((None, version), (UCD_PINNED, pinned_version)):
        words, order = build_ucd(release)
        filename = f"ucd{ver[0]}_data.hpp"
        with open(os.path.join(OUT, filename), "w", encoding="utf-8", newline="\n") as f:
            f.write(emit_ucd(words, order, ver, filename))


if __name__ == "__main__":
    main()
