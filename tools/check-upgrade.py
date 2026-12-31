"""Check the manifest's literal replacements against an installed web package."""

import argparse
import ctypes
import json
import os
import re
import subprocess
from html.parser import HTMLParser
from pathlib import Path
from zipfile import ZipFile


JS_SCRIPT_TYPES = {"", "text/javascript", "application/javascript", "module"}
JS_REPL_TOKEN_RE = re.compile(r"\$(\$|&|\d+)")
SEMVER_CLAUSE_RE = re.compile(r"^(>=|<=|>|<|=)?\s*(\d+)\.(\d+)\.(\d+)$")


def js_to_py_repl(template):
    def _sub(match):
        tok = match.group(1)
        if tok == "$":
            return "$"
        if tok == "&":
            return r"\g<0>"
        return rf"\g<{tok}>"
    return JS_REPL_TOKEN_RE.sub(_sub, template)


def parse_version_tuple(raw):
    m = re.match(r"^(\d+)\.(\d+)\.(\d+)", str(raw or "").strip())
    return tuple(int(m.group(i)) for i in (1, 2, 3)) if m else None


def satisfies_range(ver, range_expr):
    for branch in range_expr.split("||"):
        clauses = branch.strip().split()
        if not clauses:
            continue
        ok = True
        for clause in clauses:
            m = SEMVER_CLAUSE_RE.match(clause)
            if not m:
                ok = False
                break
            op = m.group(1) or "="
            target = (int(m.group(2)), int(m.group(3)), int(m.group(4)))
            if op == ">=" and not (ver >= target):
                ok = False
            elif op == "<=" and not (ver <= target):
                ok = False
            elif op == ">" and not (ver > target):
                ok = False
            elif op == "<" and not (ver < target):
                ok = False
            elif op == "=" and not (ver == target):
                ok = False
            if not ok:
                break
        if ok:
            return True
    return False


def detect_ncm_version(package_path):
    if os.name != "nt":
        return None
    exe = package_path.resolve().parent.parent / "cloudmusic.exe"
    if not exe.is_file():
        return None
    try:
        ver_dll = ctypes.windll.version
        size = ver_dll.GetFileVersionInfoSizeW(str(exe), None)
        if not size:
            return None
        buf = ctypes.create_string_buffer(size)
        if not ver_dll.GetFileVersionInfoW(str(exe), 0, size, buf):
            return None
        ptr = ctypes.c_void_p()
        length = ctypes.c_uint()
        if not ver_dll.VerQueryValueW(buf, "\\", ctypes.byref(ptr), ctypes.byref(length)):
            return None
        # VS_FIXEDFILEINFO: dwFileVersionMS at +8, dwFileVersionLS at +12
        ms = ctypes.c_uint32.from_address(ptr.value + 8).value
        ls = ctypes.c_uint32.from_address(ptr.value + 12).value
        return (ms >> 16, ms & 0xFFFF, ls >> 16)
    except Exception:
        return None


class InlineScripts(HTMLParser):
    def __init__(self):
        super().__init__()
        self.in_script = False
        self.chunks = []
        self.scripts = []

    def handle_starttag(self, tag, attrs):
        if tag != "script":
            return
        attr_map = {k.lower(): (v or "") for k, v in attrs}
        script_type = attr_map.get("type", "").split(";", 1)[0].strip().lower()
        self.in_script = "src" not in attr_map and script_type in JS_SCRIPT_TYPES
        if self.in_script:
            self.chunks = []

    def handle_endtag(self, tag):
        if tag == "script" and self.in_script:
            self.in_script = False
            text = "".join(self.chunks)
            if text.strip():
                self.scripts.append(text)
            self.chunks = []

    def handle_data(self, data):
        if self.in_script:
            self.chunks.append(data)


def check_syntax(name, script):
    result = subprocess.run(
        ["node", "--check"], input=script.encode("utf-8"), capture_output=True
    )
    if not result.returncode:
        return 0
    errors = result.stderr.decode("utf-8", errors="replace").splitlines()
    error = next((line for line in errors if line.startswith("SyntaxError:")), "")
    print(f"{name}: Node rejected the script. {error}")
    return 1


def check_package(package, manifest, syntax, target_range=None, ncm_version=None, all_ranges=False):
    matched = 0
    failed = 0
    root = Path(__file__).resolve().parents[1]
    for inject in manifest["injects"]["Main"]:
        path = root / inject["file"]
        if not path.is_file():
            print(f"{inject['file']}: missing injected script")
            failed += 1
        elif syntax:
            failed += check_syntax(inject["file"], path.read_text(encoding="utf-8"))

    hijacks = manifest["hijacks"]
    if target_range:
        if target_range not in hijacks:
            print(f"unknown hijack range: {target_range}")
            return True
        ranges = [(target_range, hijacks[target_range])]
    elif all_ranges:
        ranges = list(hijacks.items())
    else:
        ver = parse_version_tuple(ncm_version) if ncm_version else detect_ncm_version(package)
        if ver:
            ranges = [(k, v) for k, v in hijacks.items() if satisfies_range(ver, k)]
            if not ranges:
                print(f"no hijack range matches NCM {ver[0]}.{ver[1]}.{ver[2]}")
                return True
        else:
            ranges = [next(iter(hijacks.items()))]

    with ZipFile(package) as archive:
        members = archive.namelist()
        for range_key, resources in ranges:
            for url, rules in resources.items():
                prefix = url.removeprefix("orpheus://orpheus/")
                candidates = [name for name in members if name.startswith(prefix)]
                if len(candidates) != 1:
                    for rule in rules:
                        print(f"[{range_key}] {rule['id']}: resource prefix matches {len(candidates)} files")
                    failed += len(rules)
                    continue

                name = candidates[0]
                body = archive.read(name).decode("utf-8")
                for rule in rules:
                    rule_type = rule["type"]
                    if rule_type == "replace":
                        count = body.count(rule["from"])
                        if count != 1:
                            print(f"[{range_key}] {rule['id']}: {count} matches in {name}")
                            failed += 1
                            continue
                        body = body.replace(rule["from"], rule["to"], 1)
                        matched += 1
                    elif rule_type == "regex":
                        try:
                            pattern = re.compile(rule["from"])
                        except re.error as exc:
                            print(f"[{range_key}] {rule['id']}: invalid regex ({exc})")
                            failed += 1
                            continue
                        hits = list(pattern.finditer(body))
                        if len(hits) != 1:
                            print(f"[{range_key}] {rule['id']}: {len(hits)} regex matches in {name}")
                            failed += 1
                            continue
                        body = pattern.sub(js_to_py_repl(rule["to"]), body, count=1)
                        matched += 1
                    else:
                        print(f"[{range_key}] {rule['id']}: unsupported replacement type {rule_type}")
                        failed += 1
                        continue

                if not syntax:
                    continue
                if name.endswith(".html"):
                    parser = InlineScripts()
                    parser.feed(body)
                    parser.close()
                    scripts = parser.scripts
                else:
                    scripts = [body]
                for index, script in enumerate(scripts, 1):
                    failed += check_syntax(f"[{range_key}] {name} (script {index})", script)
    print(f"{matched} unique replacements, {failed} errors")
    return failed != 0


def main():
    program_files = Path(os.environ.get("ProgramFiles", "C:/Program Files"))
    default_package = program_files / "NetEase/CloudMusic/package/orpheus.ntpk"
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("package", nargs="?", type=Path, default=default_package)
    parser.add_argument("--syntax", action="store_true", help="check injected and patched JavaScript with Node")
    parser.add_argument("--range", dest="target_range", help="check only one hijack version range key")
    parser.add_argument("--ncm-version", dest="ncm_version", help="explicit NCM version (X.Y.Z) to select matching hijack range")
    parser.add_argument("--all-ranges", action="store_true", help="check every hijack version range against the package")
    args = parser.parse_args()
    manifest_path = Path(__file__).resolve().parents[1] / "manifest.json"
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    return check_package(args.package, manifest, args.syntax, args.target_range, args.ncm_version, args.all_ranges)


if __name__ == "__main__":
    raise SystemExit(main())
