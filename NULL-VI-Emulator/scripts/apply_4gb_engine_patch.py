#!/usr/bin/env python3
"""Apply NULL VI's conservative small-VRAM change to AnyXboxX's vendored VIctory.

The transformation uses unique source anchors rather than fixed unified-diff line
numbers, so it fails closed when upstream changes the relevant implementation.
"""
from __future__ import annotations

import argparse
from pathlib import Path
import sys


OLD_DOC = """/// The texture size cap, \`VICTORY_TEXTURE_MAX_SIZE=<texels>\` (256 at the
/// least; unset or 0: none). With it, the host copy of a texture the title"""

NEW_DOC = """/// The texture size cap, \`VICTORY_TEXTURE_MAX_SIZE=<texels>\` (256 at the
/// least). If unset, adapters with at most 5 GiB of dedicated VRAM use an
/// automatic 512-texel cap; an explicit 0 disables that fallback. With it,
/// the host copy of a texture the title"""

OLD_CONFIG = """        let cap = parse_max_size(std::env::var("VICTORY_TEXTURE_MAX_SIZE").ok().as_deref());"""

NEW_CONFIG = """        let configured = std::env::var("VICTORY_TEXTURE_MAX_SIZE").ok();
        let cap = match configured.as_deref() {
            Some(value) => parse_max_size(Some(value)),
            None => auto_max_size(),
        };"""

AUTO_FUNCTIONS = """/// Conservative fallback for small dedicated-memory adapters. The explicit
/// VICTORY_TEXTURE_MAX_SIZE setting always takes precedence in max_size().
fn auto_texture_cap(dedicated_bytes: u64) -> Option<u32> {
    const FIVE_GIB: u64 = 5 * (1 << 30);
    (dedicated_bytes > 0 && dedicated_bytes <= FIVE_GIB).then_some(512)
}

/// Detect a small card from the adapter actually selected by the D3D12 device.
/// This reduces host texture copies; it does not reduce the game's own scene
/// buffers or its CPU-side unified-memory copies.
fn auto_max_size() -> Option<u32> {
    let (adapter, dedicated_bytes) = crate::host::adapter_summary()?;
    let cap = auto_texture_cap(dedicated_bytes)?;
    tracing::info!(
        adapter = %adapter,
        dedicated_mib = dedicated_bytes >> 20,
        cap,
        "NULL VI 4GB AUTO CAP: applying conservative texture mip cap"
    );
    Some(cap)
}

"""

TEST_MODULE = """#[cfg(test)]
mod auto_cap_tests {
    use super::auto_texture_cap;

    const GIB: u64 = 1 << 30;

    #[test]
    fn four_gib_adapter_gets_a_512_texel_fallback() {
        assert_eq!(auto_texture_cap(4 * GIB), Some(512));
    }

    #[test]
    fn five_gib_boundary_is_included_but_six_gib_is_not() {
        assert_eq!(auto_texture_cap(5 * GIB), Some(512));
        assert_eq!(auto_texture_cap(6 * GIB), None);
    }

    #[test]
    fn zero_or_unknown_dedicated_memory_is_not_guessed() {
        assert_eq!(auto_texture_cap(0), None);
    }
}

"""

TEST_ANCHOR = """/// The first level of a \`width\` x \`height\` texture of \`levels\` levels that"""

def replace_once(text: str, old: str, new: str, label: str) -> str:
    count = text.count(old)
    if count != 1:
        raise RuntimeError(f"{label}: expected exactly one source anchor, found {count}")
    return text.replace(old, new, 1)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--repo-root", required=True, type=Path)
    args = parser.parse_args()

    source = args.repo_root / "third_party" / "victory" / "crates" / "victory-gpu" / "src" / "tiles.rs"
    if not source.is_file():
        print(f"VIctory GPU source not found: {source}", file=sys.stderr)
        return 2

    text = source.read_text(encoding="utf-8-sig")
    if "NULL VI 4GB AUTO CAP" in text:
        print("NULL VI 4 GB engine change is already installed.")
        return 0

    try:
        text = replace_once(text, OLD_DOC, NEW_DOC, "texture-cap documentation")
        text = replace_once(text, OLD_CONFIG, NEW_CONFIG, "max_size configuration")
        text = replace_once(
            text,
            TEST_ANCHOR,
            AUTO_FUNCTIONS + TEST_MODULE + TEST_ANCHOR,
            "texture-level test insertion point",
        )
    except RuntimeError as error:
        print(f"Refusing to modify an unrecognized upstream source: {error}", file=sys.stderr)
        return 3

    source.write_text(text, encoding="utf-8", newline="\n")
    print(f"Applied NULL VI 4 GB engine change to {source}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
