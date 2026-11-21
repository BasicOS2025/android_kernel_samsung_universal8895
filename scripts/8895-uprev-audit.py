#!/usr/bin/env python3
"""Inventory the vendor delta against a Linux 4.14 tree, without changing either."""
import argparse
import json
import re
import subprocess
from pathlib import Path


def tracked(root):
    return subprocess.check_output(
        ["git", "-C", str(root), "ls-files", "-z"], text=True
    ).rstrip("\0").split("\0")


def revision(root):
    return subprocess.check_output(
        ["git", "-C", str(root), "rev-parse", "HEAD"], text=True
    ).strip()


def version(root):
    data = (root / "Makefile").read_text()
    return ".".join(re.search(r"^" + key + r" = (\d+)$", data, re.M)[1]
                    for key in ("VERSION", "PATCHLEVEL", "SUBLEVEL"))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target", type=Path, required=True,
                        help="local Linux 4.14 Git checkout")
    args = parser.parse_args()
    source = Path(__file__).resolve().parents[1]
    target = args.target.resolve()
    target_version = version(target)
    if not target_version.startswith("4.14."):
        parser.error("target must be a Linux 4.14 tree")

    source_files = tracked(source)
    target_files = set(tracked(target))
    paths = (
        "arch/arm64/boot/dts/exynos/", "drivers/gpu/arm/",
        "drivers/video/fbdev/exynos/", "drivers/soc/samsung/",
        "drivers/vision/", "drivers/media/platform/exynos/",
        "drivers/ccic/", "drivers/battery_v2/",
    )
    inventory = []
    for prefix in paths:
        files = [p for p in source_files if p.startswith(prefix)]
        inventory.append({
            "path": prefix,
            "source_files": len(files),
            "absent_at_same_path": sum(p not in target_files for p in files),
            "different_at_same_path": sum(
                (source / p).read_bytes() != (target / p).read_bytes()
                for p in files if p in target_files
            ),
        })

    target_symbols = set()
    for path in target_files:
        if Path(path).name.startswith("Kconfig"):
            target_symbols.update(re.findall(
                r"^\s*(?:menu)?config\s+(\w+)",
                (target / path).read_text(errors="replace"), re.M
            ))
    configs = {}
    for device in ("dreamlte", "dream2lte", "greatlte"):
        path = source / ("arch/arm64/configs/exynos8895-" + device + "_defconfig")
        enabled = set(re.findall(r"^CONFIG_(\w+)=[ym]$", path.read_text(), re.M))
        configs[device] = sorted(enabled - target_symbols)

    print(json.dumps({
        "status": "inventory_only_not_a_working_port",
        "source_commit": revision(source),
        "source_version": version(source),
        "target_commit": revision(target),
        "target_version": target_version,
        "vendor_paths": inventory,
        "enabled_symbols_absent_from_target_kconfig": configs,
        "note": "Paths may have moved; every entry needs manual review. "
                "A matching symbol or file does not establish API compatibility.",
    }, indent=2))


if __name__ == "__main__":
    main()
