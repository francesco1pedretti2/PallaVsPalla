#!/usr/bin/env python3
"""Prepara il progetto Raymob per Palla VS Palla 3D (eseguito da .github/workflows/build.yml).
Uso: python3 android/patch_android.py android-build
"""
import glob, os, re, shutil, sys

root = sys.argv[1] if len(sys.argv) > 1 else "android-build"
cpp_dir = os.path.join(root, "app/src/main/cpp")

# 1) sorgenti del gioco -> modulo nativo (elenco automatico: nuovi file in src/ vengono inclusi da soli)
names = sorted(os.listdir("src"))
cpps = [n for n in names if n.endswith(".cpp")]
cs = [n for n in names if n.endswith(".c")]
for n in names:
    if n.endswith((".cpp", ".hpp", ".c", ".h")):
        shutil.copy(os.path.join("src", n), cpp_dir)
if os.path.exists(os.path.join(cpp_dir, "main.c")):
    os.remove(os.path.join(cpp_dir, "main.c"))

# 2) CMake di Raymob
p = os.path.join(cpp_dir, "CMakeLists.txt")
txt = open(p).read()
allsrc = " ".join(cpps + cs)
if "main.cpp" not in txt:
    if "main.c" in txt:
        txt = txt.replace("main.c", allsrc)
    elif "*.c" in txt and "*.cpp" not in txt:
        txt = txt.replace("*.c", "*.c *.cpp")
txt = "set(CMAKE_CXX_STANDARD 17)\n" + txt + "\nset_source_files_properties(" + " ".join(cpps) + " PROPERTIES COMPILE_OPTIONS -std=c++17)\n"
open(p, "w").write(txt)

# 3) nome app e id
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

# 4) NativeLoader.java: cerchiamo il file (serve il package per il servizio e per il manifest)
loaders = glob.glob(os.path.join(root, "app/src/main/java/**/NativeLoader.java"), recursive=True)
if not loaders:
    print("ATTENZIONE: NativeLoader.java non trovato: tastiera, rete e notifiche non saranno disponibili", file=sys.stderr)
    sys.exit(1)
loader = loaders[0]
src = open(loader).read()
pkg_m = re.search(r"^package\s+([\w.]+)\s*;", src, re.M)
pkg = pkg_m.group(1) if pkg_m else ""
service_name = (pkg + "." if pkg else ".") + "AiKeepAliveService"

# 5) manifest: permessi + servizio in primo piano
p = os.path.join(root, "app/src/main/AndroidManifest.xml")
m = open(p).read()
for perm in ("INTERNET", "VIBRATE", "ACCESS_NETWORK_STATE", "POST_NOTIFICATIONS", "FOREGROUND_SERVICE", "FOREGROUND_SERVICE_DATA_SYNC"):
    if "android.permission." + perm not in m:
        m = m.replace("<application", '    <uses-permission android:name="android.permission.' + perm + '" />\n    <application', 1)
if "enableOnBackInvokedCallback" not in m:   # il tasto Indietro resta quello classico (il gioco lo gestisce da solo)
    m = m.replace("<application", '<application android:enableOnBackInvokedCallback="false"', 1)
if "AiKeepAliveService" not in m:
    m = m.replace("</application>", '    <service android:name="' + service_name + '" android:exported="false" android:foregroundServiceType="dataSync" />\n    </application>', 1)
open(p, "w").write(m)

# 6) NativeLoader.java: notch/fullscreen + tastiera nativa + rete + notifiche
methods = open("android/native_methods.java.txt").read()
service_tpl = open("android/AiKeepAliveService.java.txt").read()
hook = "super.onCreate(savedInstanceState);"
cutout = ("\n        if (android.os.Build.VERSION.SDK_INT >= 28) { android.view.WindowManager.LayoutParams lp = getWindow().getAttributes(); "
          "lp.layoutInDisplayCutoutMode = android.view.WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES; getWindow().setAttributes(lp); }")
txt = src
if hook in txt and "LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES" not in txt:
    txt = txt.replace(hook, hook + cutout, 1)
if "callHttp" not in txt:
    extra = ""
    # stato primo piano/sfondo: serve a decidere se mostrare la notifica "palla pronta"
    if re.search(r"void\s+onResume\s*\(", txt):
        txt = re.sub(r"(void\s+onResume\s*\(\s*\)\s*\{)", r"\1\n        appForeground = true;", txt, count=1)
    else:
        extra += "\n    @Override protected void onResume() { super.onResume(); appForeground = true; }\n"
    if re.search(r"void\s+onPause\s*\(", txt):
        txt = re.sub(r"(void\s+onPause\s*\(\s*\)\s*\{)", r"\1\n        appForeground = false;", txt, count=1)
    else:
        extra += "\n    @Override protected void onPause() { super.onPause(); appForeground = false; }\n"
    idx = txt.rfind("}")
    txt = txt[:idx] + methods + extra + "\n}\n"
open(loader, "w").write(txt)
open(os.path.join(os.path.dirname(loader), "AiKeepAliveService.java"), "w").write(service_tpl.replace("__PACKAGE__", pkg) if pkg else service_tpl.replace("package __PACKAGE__;\n", ""))

# 7) utility Kotlin
dst = os.path.join(root, "app/src/main/java/com/pallavspalla/game")
os.makedirs(dst, exist_ok=True)
shutil.copy("android/GameUtils.kt", dst)
print("Patch Android completata:", " ".join(cpps + cs))
