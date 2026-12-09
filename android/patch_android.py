#!/usr/bin/env python3
"""Prepara il progetto Raymob per Palla VS Palla 3D (Android 15-17, One UI 9, Galaxy A36)."""
import glob, os, re, shutil, sys

root = sys.argv[1] if len(sys.argv) > 1 else "android-build"
cpp_dir = os.path.join(root, "app/src/main/cpp")

names = sorted(os.listdir("src"))
cpps = [n for n in names if n.endswith(".cpp")]
cs = [n for n in names if n.endswith(".c")]
for n in names:
    if n.endswith((".cpp", ".hpp", ".c", ".h")):
        shutil.copy(os.path.join("src", n), cpp_dir)
if os.path.exists(os.path.join(cpp_dir, "main.c")):
    os.remove(os.path.join(cpp_dir, "main.c"))

p = os.path.join(cpp_dir, "CMakeLists.txt")
txt = open(p).read()
allsrc = " ".join(cpps + cs)
if "main.cpp" not in txt:
    if "main.c" in txt:
        txt = txt.replace("main.c", allsrc)
    elif "*.c" in txt and "*.cpp" not in txt:
        txt = txt.replace("*.c", "*.c *.cpp")
# Allineamento 16KB page size per Android 15-17
txt = "set(CMAKE_CXX_STANDARD 17)\nadd_link_options(-Wl,-z,max-page-size=16384)\n" + txt + "\nset_source_files_properties(" + " ".join(cpps) + " PROPERTIES COMPILE_OPTIONS -std=c++17)\n"
open(p, "w").write(txt)

p = os.path.join(root, "gradle.properties")
out = []
for l in open(p).read().splitlines():
    if l.startswith("app.name="):
        out.append("app.name=Palla VS Palla 3D")
    elif l.startswith("app.application_id="):
        out.append("app.application_id=com.pallavspalla.game")
    else:
        out.append(l)
open(p, "w").write("\n".join(out) + "\n")

loaders = glob.glob(os.path.join(root, "app/src/main/java/**/NativeLoader.java"), recursive=True)
if not loaders:
    print("ATTENZIONE: NativeLoader.java non trovato", file=sys.stderr)
    sys.exit(1)
loader = loaders[0]
src = open(loader).read()
pkg_m = re.search(r"\bpackage\s+([\w.]+)\s*;", src)
pkg = pkg_m.group(1) if pkg_m else ""
service_name = (pkg + "." if pkg else ".") + "AiKeepAliveService"

p = os.path.join(root, "app/src/main/AndroidManifest.xml")
m = open(p).read()
for perm in ("INTERNET", "VIBRATE", "ACCESS_NETWORK_STATE", "POST_NOTIFICATIONS", "FOREGROUND_SERVICE", "FOREGROUND_SERVICE_DATA_SYNC"):
    if "android.permission." + perm not in m:
        m = m.replace("<application", '    <uses-permission android:name="android.permission.' + perm + '" />\n    <application', 1)
if "enableOnBackInvokedCallback" not in m:
    m = m.replace("<application", '<application android:enableOnBackInvokedCallback="false" android:isGame="true" android:appCategory="game"', 1)
if "AiKeepAliveService" not in m:
    m = m.replace("</application>", '    <service android:name="' + service_name + '" android:exported="false" android:foregroundServiceType="dataSync" />\n    </application>', 1)
open(p, "w").write(m)

methods = open("android/native_methods.java.txt").read()
service_tpl = open("android/AiKeepAliveService.java.txt").read()
hook = "super.onCreate(savedInstanceState);"
cutout = ("\n        if (android.os.Build.VERSION.SDK_INT >= 28) { android.view.WindowManager.LayoutParams lp = getWindow().getAttributes(); "
          "lp.layoutInDisplayCutoutMode = android.view.WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES; getWindow().setAttributes(lp); }\n        applyImmersiveMode();")
txt = src
if hook in txt and "LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES" not in txt:
    txt = txt.replace(hook, hook + cutout, 1)
if "callHttp" not in txt:
    extra = ""
    if re.search(r"void\s+onResume\s*\(", txt):
        txt = re.sub(r"(void\s+onResume\s*\(\s*\)\s*\{)", r"\1\n        appForeground = true;\n        applyImmersiveMode();", txt, count=1)
    else:
        extra += "\n    @Override protected void onResume() { super.onResume(); appForeground = true; applyImmersiveMode(); }\n"
    if re.search(r"void\s+onPause\s*\(", txt):
        txt = re.sub(r"(void\s+onPause\s*\(\s*\)\s*\{)", r"\1\n        appForeground = false;", txt, count=1)
    else:
        extra += "\n    @Override protected void onPause() { super.onPause(); appForeground = false; }\n"
    idx = txt.rfind("}")
    txt = txt[:idx] + methods + extra + "\n}\n"
open(loader, "w").write(txt)
svc_txt = re.sub(r"^package\s+[^;]+;\s*\n?", (f"package {pkg};\n" if pkg else ""), service_tpl, count=1, flags=re.M)
open(os.path.join(os.path.dirname(loader), "AiKeepAliveService.java"), "w").write(svc_txt)

dst = os.path.join(root, "app/src/main/java/com/pallavspalla/game")
os.makedirs(dst, exist_ok=True)
shutil.copy("android/GameUtils.kt", dst)
print("Patch Android completata:", " ".join(cpps + cs))