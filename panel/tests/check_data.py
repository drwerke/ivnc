# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks of the data files. usage: check_data.py <folder written by test_core files>"""
import glob
import plistlib
import re
import subprocess
import sys

errors = []


def check(ok, what):
    if not ok:
        errors.append(what)


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def plist(path):
    with open(path, "rb") as f:
        return plistlib.load(f)


# what the C code writes, with the types the server expects
written = plist(sys.argv[1] + "/written.plist")
check(written == {"Enabled": True, "Port": 6001, "FPS": 30, "Scale": 0.5,
                  "ViewOnly": True, "AllowLAN": True, "Quality": "fast",
                  "HardwareVideo": False, "Network": "slow"}, "written values")
check([type(written[k]) for k in ("Enabled", "Port", "FPS", "Scale")] == [bool, int, int, float],
      "written types")
defaults = plist(sys.argv[1] + "/defaults.plist")
check(defaults == {"Enabled": False, "Port": 5900, "FPS": 20, "ViewOnly": False,
                   "AllowLAN": False, "Quality": "balanced",
                   "HardwareVideo": True, "Network": "auto"}, "default values")
check(type(defaults["Enabled"]) is bool, "default types")
full = plist(sys.argv[1] + "/full.plist")
check(full == dict(defaults, Scale=1) and type(full.get("Scale")) is int, "full size")

# string tables: same keys and same format arguments everywhere
line = re.compile(r'^"([A-Z_]+)" = "((?:[^"\\]|\\.)*)";$')
tables = {}
for lang in ("en", "it", "de", "es", "fr"):
    table = {}
    for text in read(f"bundle/{lang}.lproj/Localizable.strings").splitlines():
        if text.startswith("/*") or not text:
            continue
        m = line.match(text)
        check(m, f"{lang}: bad line {text!r}")
        if m:
            check(m[1] not in table and m[2], f"{lang}: repeated or empty {m[1]}")
            table[m[1]] = m[2]
    tables[lang] = table
for lang, table in tables.items():
    check(table.keys() == tables["en"].keys(), f"{lang}: keys differ")
    for key, value in table.items():
        args = lambda s: sorted(re.findall(r"%(?:\d\$)?[@d]", s))
        check(args(value) == args(tables["en"].get(key, "")), f"{lang}: arguments of {key}")

# every key used by the code exists, and every key is used
code = "".join(read(p) for p in glob.glob("src/*.m"))
literals = set(re.findall(r'@"([A-Z][A-Z_]+)"', code))
literals.discard("LICENSE")  # a resource name, not a key
check(literals == set(tables["en"]), f"keys: {sorted(literals ^ set(tables['en']))}")

info = plist("bundle/Info.plist")
version = re.search(r"^Version: ([0-9.]+)", read("../packaging/control"), re.M)[1]
check(info["CFBundleShortVersionString"] == info["CFBundleVersion"] == version, "version")
entry = plist("layout/Library/PreferenceLoader/Preferences/iVNC.plist")
job = plist("layout/Library/LaunchDaemons/io.github.drwerke.ivnc.plist")
check(info["CFBundleExecutable"] == entry["entry"]["bundle"] == "iVNC", "bundle name")
check(f"@implementation {info['NSPrincipalClass']} " in code, "principal class")
check(entry["filter"]["CoreFoundationVersion"] == [793.0, 847.2], "filter")
check(job["UserName"] == "mobile" and job["RunAtLoad"] and "KeepAlive" not in job, "job")
prefs, trigger = job["WatchPaths"]
check(prefs == job["ProgramArguments"][-1], "watched preferences")
for path in (prefs, job["ProgramArguments"][0]):
    check(path in code, f"path not in the code: {path}")
for script in ("debian/postinst", "debian/prerm"):
    check(subprocess.run(["sh", "-n", script]).returncode == 0, f"syntax of {script}")
check(trigger.endswith("/trigger") and '"$data/trigger"' in read("debian/postinst"), "trigger")
embedded = re.search(r"<<'PLIST'\n(.*?)\nPLIST\n", read("debian/postinst"), re.S)
check(embedded and plistlib.loads(embedded[1].encode()) == {"Enabled": False}, "first plist")

for name, side in (("icon.png", 29), ("icon@2x.png", 58)):
    with open("bundle/" + name, "rb") as f:
        head = f.read(24)
    check(head[16:24] == side.to_bytes(4, "big") * 2, f"size of {name}")

# no home folders in anything tracked or new
files = subprocess.run(["git", "ls-files", "-co", "--exclude-standard", "-z"],
                       capture_output=True, text=True, check=True).stdout.split("\0")
for path in filter(None, files):
    with open(path, "rb") as f:
        check(not re.search(rb"/(home|Users)/[a-z]", f.read()), f"home path in {path}")

for e in errors:
    print("FAIL:", e)
print("data checks:", "failed" if errors else "ok")
sys.exit(bool(errors))
