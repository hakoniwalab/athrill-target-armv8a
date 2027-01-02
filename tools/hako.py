#!/usr/bin/env python3
"""Builds, checks and installs athrill3 for Armv8-A: what the Recipe
athrill-armv8a-build of the Hakoniwa Business Pack calls. Python only.
macOS and Linux build with the host's compiler, Windows with Zig."""
from __future__ import annotations

import argparse
import json
import os
import platform
import re
import shutil
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Mapping


COMPONENT_ID = "athrill-target-armv8a"
COMPONENT_VERSION = "0.3.0"
# The athrill3 of athrill-target-stm32 goes to the same bin directory.
INSTALLED_NAME = "athrill3-armv8a"
VALID_BUILD_TYPES = {"Debug", "Release", "RelWithDebInfo", "MinSizeRel"}
SMOKE_CLOCKS = "3000000"
# Paths next to this repository, and a file each checkout has.
SIBLINGS = {
    "athrill": "cmake/AthrillCore.cmake",
    "athrill_arm_common": "include/arm_common/a64_profile.h",
    "athrill_device": "cmake/zig-windows.cmake",
    "sljit": "sljit_src/sljitLir.c",
    "libyaml": "include/yaml.h",
}
DEFAULT_CONFIG: dict[str, Any] = {
    "version": 1,
    "build": {"type": "Release", "dir": ".hako/build", "parallel": 0},
    "features": {"jit": True},
    "validation": {"tests": True},
    "paths": {f"{name}_root": "../" + name.replace("_", "-") for name in SIBLINGS},
}


class ConfigError(RuntimeError):
    pass


def _strip_comment(text: str) -> str:
    quote: str | None = None
    escaped = False
    out: list[str] = []
    for ch in text:
        if escaped:
            out.append(ch)
            escaped = False
        elif ch == "\\" and quote:
            out.append(ch)
            escaped = True
        elif ch in {"'", '"'}:
            quote = None if quote == ch else ch if quote is None else quote
            out.append(ch)
        elif ch == "#" and quote is None:
            break
        else:
            out.append(ch)
    return "".join(out).rstrip()


def _parse_scalar(text: str) -> Any:
    value = text.strip()
    if not value:
        return {}
    lowered = value.lower()
    if lowered == "true":
        return True
    if lowered == "false":
        return False
    if lowered in {"null", "~"}:
        return None
    if value.startswith(("'", '"')):
        if len(value) < 2 or value[-1] != value[0]:
            raise ConfigError(f"unterminated quoted scalar: {value}")
        if value[0] == '"':
            try:
                return json.loads(value)
            except json.JSONDecodeError as exc:
                raise ConfigError(f"invalid quoted scalar: {value}") from exc
        return value[1:-1].replace("''", "'")
    try:
        return int(value)
    except ValueError:
        return value


def load_simple_yaml(path: Path) -> dict[str, Any]:
    root: dict[str, Any] = {}
    stack: list[tuple[int, dict[str, Any]]] = [(-1, root)]
    try:
        lines = path.read_text(encoding="utf-8").splitlines()
    except OSError as exc:
        raise ConfigError(f"cannot read build manifest: {path}: {exc}") from exc
    for lineno, raw in enumerate(lines, 1):
        if "\t" in raw:
            raise ConfigError(f"{path}:{lineno}: tabs are not allowed")
        line = _strip_comment(raw)
        if not line.strip():
            continue
        stripped = line.lstrip(" ")
        indent = len(line) - len(stripped)
        if stripped.startswith("-"):
            raise ConfigError(f"{path}:{lineno}: sequences are not supported")
        if ":" not in stripped:
            raise ConfigError(f"{path}:{lineno}: expected 'key: value'")
        key, raw_value = stripped.split(":", 1)
        key = key.strip()
        while stack and indent <= stack[-1][0]:
            stack.pop()
        if not key or not stack:
            raise ConfigError(f"{path}:{lineno}: invalid mapping")
        parent = stack[-1][1]
        if key in parent:
            raise ConfigError(f"{path}:{lineno}: duplicate key: {key}")
        value = _parse_scalar(raw_value)
        parent[key] = value
        if isinstance(value, dict):
            stack.append((indent, value))
    return root


def _merge_known(
    defaults: Mapping[str, Any], overrides: Mapping[str, Any], prefix: str = ""
) -> dict[str, Any]:
    unknown = sorted(set(overrides) - set(defaults))
    if unknown:
        raise ConfigError(
            f"unknown key(s) under {prefix or 'root'}: {', '.join(unknown)}"
        )
    result: dict[str, Any] = {}
    for key, default in defaults.items():
        value = overrides.get(key, default)
        path = f"{prefix}.{key}" if prefix else key
        if isinstance(default, Mapping):
            if not isinstance(value, Mapping):
                raise ConfigError(f"{path} must be a mapping")
            result[key] = _merge_known(default, value, path)
        else:
            result[key] = value
    return result


def resolve_config(raw: Mapping[str, Any]) -> dict[str, Any]:
    cfg = _merge_known(DEFAULT_CONFIG, raw)
    if cfg["version"] != 1:
        raise ConfigError("version must be 1")
    if cfg["build"]["type"] not in VALID_BUILD_TYPES:
        raise ConfigError("build.type must be " + ", ".join(sorted(VALID_BUILD_TYPES)))
    if not isinstance(cfg["build"]["dir"], str) or not cfg["build"]["dir"].strip():
        raise ConfigError("build.dir must be a non-empty string")
    parallel = cfg["build"]["parallel"]
    if not isinstance(parallel, int) or isinstance(parallel, bool) or parallel < 0:
        raise ConfigError("build.parallel must be a non-negative integer")
    for section, key in (("features", "jit"), ("validation", "tests")):
        if not isinstance(cfg[section][key], bool):
            raise ConfigError(f"{section}.{key} must be true or false")
    for key, value in cfg["paths"].items():
        if not isinstance(value, str) or not value.strip():
            raise ConfigError(f"paths.{key} must be a non-empty string")
    return cfg


def _host_platform() -> tuple[str, str]:
    os_name = (
        "windows"
        if sys.platform == "win32"
        else "macos"
        if sys.platform == "darwin"
        else "linux"
    )
    machine = platform.machine().lower()
    arch = {
        "amd64": "x64",
        "x86_64": "x64",
        "arm64": "arm64",
        "aarch64": "arm64",
    }.get(machine, machine or "unknown")
    return os_name, arch


def _resolve_path(value: str, repo_root: Path) -> Path:
    path = Path(value).expanduser()
    return (repo_root / path).resolve() if not path.is_absolute() else path.resolve()


@dataclass
class BuildContext:
    repo_root: Path
    manifest: Path
    cfg: dict[str, Any]
    build_dir: Path
    siblings: dict[str, Path]
    platform_name: str
    arch: str
    dry_run: bool

    @property
    def suffix(self) -> str:
        return ".exe" if self.platform_name == "windows" else ""


def create_context(manifest: Path, repo_root: Path, dry_run: bool = False) -> BuildContext:
    cfg = resolve_config(load_simple_yaml(manifest))
    platform_name, arch = _host_platform()
    return BuildContext(
        repo_root=repo_root,
        manifest=manifest,
        cfg=cfg,
        build_dir=_resolve_path(cfg["build"]["dir"], repo_root),
        siblings={name: _resolve_path(cfg["paths"][f"{name}_root"], repo_root) for name in SIBLINGS},
        platform_name=platform_name,
        arch=arch,
        dry_run=dry_run,
    )


def _run(ctx: BuildContext, command: list[str]) -> None:
    print("+", subprocess.list2cmdline(command) if ctx.platform_name == "windows" else " ".join(command), flush=True)
    if not ctx.dry_run:
        subprocess.run(command, cwd=ctx.repo_root, check=True)


def configure_command(ctx: BuildContext) -> list[str]:
    command = ["cmake", "--fresh", "-S", ".", "-B", str(ctx.build_dir)]
    if ctx.platform_name == "windows":
        command += [
            "-G",
            "Ninja",
            f"-DCMAKE_TOOLCHAIN_FILE={ctx.siblings['athrill_device'] / 'cmake' / 'zig-windows.cmake'}",
            "-DATHRILL_ENABLE_LTO=OFF",
        ]
    return command + [
        f"-DCMAKE_BUILD_TYPE={ctx.cfg['build']['type']}",
        f"-DATHRILL_SOURCE_DIR={ctx.siblings['athrill']}",
        f"-DATHRILL_ARM_COMMON_DIR={ctx.siblings['athrill_arm_common']}",
        f"-DATHRILL_DEVICE_DIR={ctx.siblings['athrill_device']}",
        f"-DATHRILL_SLJIT_DIR={ctx.siblings['sljit']}",
        f"-DATHRILL_DEVICE_YAML_SOURCE_DIR={ctx.siblings['libyaml']}",
        f"-DATHRILL_ENABLE_JIT={'ON' if ctx.cfg['features']['jit'] else 'OFF'}",
        f"-DBUILD_TESTING={'ON' if ctx.cfg['validation']['tests'] else 'OFF'}",
    ]


def configure(ctx: BuildContext) -> None:
    _run(ctx, configure_command(ctx))
    write_resolved(ctx)


def build(ctx: BuildContext) -> None:
    configure(ctx)
    # Only athrill3: the test programs are for `test`.
    command = ["cmake", "--build", str(ctx.build_dir), "--target", "athrill3"]
    _run(ctx, command + ["--parallel", str(ctx.cfg["build"]["parallel"] or os.cpu_count() or 2)])


def test(ctx: BuildContext) -> None:
    if not ctx.cfg["validation"]["tests"]:
        print("SKIP validation.tests=false")
        return
    _run(ctx, ["cmake", "--build", str(ctx.build_dir), "--parallel", str(ctx.cfg["build"]["parallel"] or os.cpu_count() or 2)])
    _run(ctx, ["ctest", "--test-dir", str(ctx.build_dir), "--output-on-failure"])


def smoke_problem(output: str, expected: str, returncode: int, jit: bool) -> str | None:
    if returncode != 1:
        return f"exit status {returncode}, expected 1 (the clock limit)"
    if expected.strip() not in output:
        return "the program's output differs from test/hello/hello.expected"
    if f"EXIT for timeout({SMOKE_CLOCKS})." not in output:
        return "no line of the clock limit"
    if jit and not re.search(r"^INFO: JIT: [1-9]", output, re.MULTILINE):
        return "the JIT did not run"
    return None


def smoke(ctx: BuildContext) -> None:
    hello = ctx.repo_root / "test" / "hello"
    jit = ctx.cfg["features"]["jit"]
    executable = ctx.build_dir / f"athrill3{ctx.suffix}"
    config = ctx.build_dir / "smoke-device.txt"
    command = [str(executable), "-c1", "-m", str(hello / "memory.txt"), "-d", str(config), "-t", SMOKE_CLOCKS, str(hello / "hello.elf")]
    print("+", " ".join(command), flush=True)
    if ctx.dry_run:
        return
    if not executable.is_file():
        raise ConfigError(f"built executable not found: {executable}")
    config.write_text("DEVICE_CPU_FREQ 100\n" + ("DEVICE_CONFIG_ARMV8A_JIT 1\n" if jit else ""), encoding="utf-8")
    result = subprocess.run(
        command, cwd=ctx.build_dir, capture_output=True, text=True, encoding="utf-8", errors="replace", check=False, timeout=60
    )
    output = result.stdout + result.stderr
    print(output, end="" if output.endswith("\n") or not output else "\n")
    problem = smoke_problem(output, (hello / "hello.expected").read_text(encoding="utf-8"), result.returncode, jit)
    if problem:
        raise ConfigError(f"behavioral smoke failed: {problem}")
    print("PASS behavioral smoke")


def _yaml_scalar(value: Any) -> str:
    if isinstance(value, bool):
        return str(value).lower()
    if isinstance(value, int):
        return str(value)
    if value is None:
        return "null"
    return json.dumps(str(value), ensure_ascii=False)


def _dump_yaml(data: Mapping[str, Any], indent: int = 0) -> str:
    lines: list[str] = []
    prefix = " " * indent
    for key, value in data.items():
        if isinstance(value, Mapping):
            lines.append(f"{prefix}{key}:")
            lines.append(_dump_yaml(value, indent + 2).rstrip())
        else:
            lines.append(f"{prefix}{key}: {_yaml_scalar(value)}")
    return "\n".join(lines) + "\n"


def _git_revision(repo: Path) -> str:
    result = subprocess.run(
        ["git", "-c", f"safe.directory={repo}", "-C", str(repo), "rev-parse", "HEAD"],
        capture_output=True,
        text=True,
        check=False,
    )
    return result.stdout.strip() if result.returncode == 0 else "unknown"


def _revisions(ctx: BuildContext) -> dict[str, str]:
    return {f"{name}_commit": _git_revision(path) for name, path in ctx.siblings.items()}


def write_resolved(ctx: BuildContext) -> Path:
    path = ctx.build_dir / "resolved-build.yaml"
    if not ctx.dry_run:
        record = {
            "version": 1,
            "component": COMPONENT_ID,
            "source_manifest": str(ctx.manifest),
            "platform": {"os": ctx.platform_name, "architecture": ctx.arch},
            "build": {**ctx.cfg["build"], "dir": str(ctx.build_dir)},
            "features": ctx.cfg["features"],
            "validation": ctx.cfg["validation"],
            "paths": {f"{name}_root": str(path) for name, path in ctx.siblings.items()},
            "source_revisions": _revisions(ctx),
        }
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(_dump_yaml(record), encoding="utf-8")
    return path


def write_receipt(ctx: BuildContext, install_dir: Path) -> Path:
    receipts = install_dir / "share" / "hakoniwa" / "receipts"
    resolved = Path("share/hakoniwa/receipts/resolved") / f"{COMPONENT_ID}.yaml"
    capabilities = {
        "target_armv8a": True,
        "usage_smoke": ctx.cfg["validation"]["tests"],
        **ctx.cfg["features"],
        **_revisions(ctx),
    }
    lines = [
        "schema_version: 1",
        "component:",
        f"  id: {COMPONENT_ID}",
        f"  version: {COMPONENT_VERSION}",
        f"  source_revision: {_yaml_scalar(_git_revision(ctx.repo_root))}",
        "platform:",
        f"  os: {ctx.platform_name}",
        f"  architecture: {ctx.arch}",
        f"  toolchain: {'zig' if ctx.platform_name == 'windows' else 'host-default'}",
        "install:",
        f"  prefix: {_yaml_scalar(install_dir)}",
        "capabilities:",
        *(f"  {key}: {_yaml_scalar(value)}" for key, value in capabilities.items()),
        "build_limits: {}",
        "dependencies: {}",
        "artifacts:",
        f"  - path: {_yaml_scalar(f'bin/{INSTALLED_NAME}{ctx.suffix}')}",
        "    kind: executable",
        f"resolved_manifest: {_yaml_scalar(resolved.as_posix())}",
    ]
    receipt = receipts / f"{COMPONENT_ID}.yaml"
    if not ctx.dry_run:
        (install_dir / resolved).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(write_resolved(ctx), install_dir / resolved)
        receipt.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return receipt


def install(ctx: BuildContext, install_dir: Path) -> None:
    source = ctx.build_dir / f"athrill3{ctx.suffix}"
    destination = install_dir / "bin" / f"{INSTALLED_NAME}{ctx.suffix}"
    print(f"+ install {source} {destination}")
    if not ctx.dry_run:
        if not source.is_file():
            raise ConfigError(f"built executable not found: {source}")
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, destination)
    print(f"Receipt: {write_receipt(ctx, install_dir)}")


def doctor(ctx: BuildContext) -> bool:
    checks = {"cmake": shutil.which("cmake") is not None}
    if ctx.platform_name == "windows":
        checks["zig"] = shutil.which("zig") is not None
        checks["ninja"] = shutil.which("ninja") is not None
    else:
        checks["C compiler"] = any(shutil.which(name) for name in ("cc", "clang", "gcc"))
        checks["C++ compiler"] = any(shutil.which(name) for name in ("c++", "clang++", "g++"))
    for name, path in ctx.siblings.items():
        checks[f"{name.replace('_', '-')} checkout ({path})"] = (path / SIBLINGS[name]).is_file()
    for name, ok in checks.items():
        print(f"{'OK' if ok else 'NG'} {name}")
    print(f"INFO platform={ctx.platform_name}/{ctx.arch}")
    print(f"INFO build_dir={ctx.build_dir}")
    return all(checks.values())


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Business Pack build entry point for Athrill Armv8-A")
    parser.add_argument("--config", help="build manifest (default: repository root/hakoniwa-build.yaml)")
    parser.add_argument("--install-dir", help="install prefix (required for install)")
    parser.add_argument("--dry-run", action="store_true")
    parser.add_argument("operation", choices=("doctor", "configure", "build", "test", "install", "smoke"))
    args = parser.parse_args(argv)
    repo_root = Path(__file__).resolve().parents[1]
    manifest = Path(args.config).resolve() if args.config else repo_root / "hakoniwa-build.yaml"
    try:
        ctx = create_context(manifest, repo_root, args.dry_run)
        if args.operation == "doctor":
            return 0 if doctor(ctx) else 1
        if args.operation == "install":
            if not args.install_dir:
                raise ConfigError("install requires --install-dir")
            install(ctx, Path(args.install_dir).resolve())
        else:
            {"configure": configure, "build": build, "test": test, "smoke": smoke}[args.operation](ctx)
        return 0
    except (ConfigError, subprocess.CalledProcessError, subprocess.TimeoutExpired) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
