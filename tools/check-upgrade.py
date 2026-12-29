"""Check the manifest's literal replacements against an installed web package."""

import argparse
import json
import os
import subprocess
from html.parser import HTMLParser
from pathlib import Path
from zipfile import ZipFile


JS_SCRIPT_TYPES = {"", "text/javascript", "application/javascript", "module"}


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


def check_package(package, manifest, syntax):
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

    with ZipFile(package) as archive:
        members = archive.namelist()
        for resources in manifest["hijacks"].values():
            for url, rules in resources.items():
                prefix = url.removeprefix("orpheus://orpheus/")
                candidates = [name for name in members if name.startswith(prefix)]
                if len(candidates) != 1:
                    for rule in rules:
                        print(f"{rule['id']}: resource prefix matches {len(candidates)} files")
                    failed += len(rules)
                    continue

                name = candidates[0]
                body = archive.read(name).decode("utf-8")
                for rule in rules:
                    if rule["type"] != "replace":
                        print(f"{rule['id']}: unsupported replacement type {rule['type']}")
                        failed += 1
                        continue
                    count = body.count(rule["from"])
                    if count != 1:
                        print(f"{rule['id']}: {count} matches in {name}")
                        failed += 1
                        continue
                    body = body.replace(rule["from"], rule["to"], 1)
                    matched += 1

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
                    failed += check_syntax(f"{name} (script {index})", script)
    print(f"{matched} unique replacements, {failed} errors")
    return failed != 0


def main():
    program_files = Path(os.environ.get("ProgramFiles", "C:/Program Files"))
    default_package = program_files / "NetEase/CloudMusic/package/orpheus.ntpk"
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("package", nargs="?", type=Path, default=default_package)
    parser.add_argument("--syntax", action="store_true", help="check injected and patched JavaScript with Node")
    args = parser.parse_args()
    manifest_path = Path(__file__).resolve().parents[1] / "manifest.json"
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    return check_package(args.package, manifest, args.syntax)


if __name__ == "__main__":
    raise SystemExit(main())
