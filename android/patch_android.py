#!/usr/bin/env python3
"""Prepara il progetto Raymob per Palla VS Palla 3D + llama.cpp + PocketPy (Python 3 vero)."""
import glob, os, re, shutil, subprocess, sys, urllib.request

root = sys.argv[1] if len(sys.argv) > 1 else "android-build"
cpp_dir = os.path.join(root, "app/src/main/cpp")

# 1) Sorgenti del gioco -> modulo nativo
names = sorted(os.listdir("src"))
cpps = [n for n in names if n.endswith(".cpp")]
cs = [n for n in names if n.endswith(".c")]
for n in names:
    if n.endswith((".cpp", ".hpp", ".c", ".h")):
        shutil.copy(os.path.join("src", n), cpp_dir)
if os.path.exists(os.path.join(cpp_dir, "main.c")):
    os.remove(os.path.join(cpp_dir, "main.c"))

# 2) Scarica PocketPy v2.2.1 (Python 3 vero, ~1.2 MB)
for fn in ("pocketpy.h", "pocketpy.c"):
    dst_fn = os.path.join(cpp_dir, fn)
    if not os.path.exists(dst_fn) or os.path.getsize(dst_fn) < 10_000:
        url = f"https://github.com/pocketpy/pocketpy/releases/download/v2.2.1/{fn}"
        print("Scarico PocketPy:", url)
        try:
            subprocess.run(["curl", "-L", "--fail", "--retry", "3", "-o", dst_fn, url], check=True)
        except Exception:
            urllib.request.urlretrieve(url, dst_fn)

# 3) CMake di Raymob: sorgenti + pocketpy.c (-O3 C11) + llama.cpp (-O3) + 16KB page alignment
p = os.path.join(cpp_dir, "CMakeLists.txt")
txt = open(p).read()
allsrc = " ".join(cpps + cs + ["pocketpy.c"])
if "main.cpp" not in txt:
    if "main.c" in txt:
        txt = txt.replace("main.c", allsrc)
    elif "*.c" in txt and "*.cpp" not in txt:
        txt = txt.replace("*.c", "*.c *.cpp")

m_lib = re.search(r"add_library\s*\(\s*([^\s)]+)\s+SHARED", txt)
target_name = m_lib.group(1) if m_lib else "${CMAKE_PROJECT_NAME}"

extra_cmake = f"""
set_source_files_properties(pocketpy.c PROPERTIES COMPILE_OPTIONS "-std=c11;-O3;-DPK_ENABLE_OS=0;-DPK_ENABLE_THREADS=0")
include(FetchContent)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(LLAMA_CURL OFF CACHE BOOL "" FORCE)
set(LLAMA_OPENSSL OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_COMMON OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_SERVER OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(GGML_OPENMP OFF CACHE BOOL "" FORCE)
set(GGML_NATIVE OFF CACHE BOOL "" FORCE)
set(GGML_LLAMAFILE OFF CACHE BOOL "" FORCE)
set(GGML_RPC OFF CACHE BOOL "" FORCE)
FetchContent_Declare(llama GIT_REPOSITORY https://github.com/ggml-org/llama.cpp.git GIT_TAG b5200 GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(llama)
foreach(_lt llama ggml ggml-cpu ggml-base)
    if(TARGET ${{_lt}})
        target_compile_options(${{_lt}} PRIVATE -O3)
    endif()
endforeach()
target_link_libraries({target_name} llama android)
"""

txt = "set(CMAKE_CXX_STANDARD 17)\nadd_link_options(-Wl,-z,max-page-size=16384)\n" + txt + "\nset_source_files_properties(" + " ".join(cpps) + " PROPERTIES COMPILE_OPTIONS -std=c++17)\n" + extra_cmake
open(p, "w").write(txt)

# 4) app/build.gradle: solo arm64-v8a + noCompress per model.gguf
gp_path = os.path.join(root, "app/build.gradle")
if os.path.exists(gp_path):
    bg = open(gp_path).read()
    if "abiFilters" in bg:
        bg = re.sub(r"abiFilters\s+[^\n]+", "abiFilters 'arm64-v8a'", bg)
    elif "defaultConfig {" in bg:
        bg = bg.replace("defaultConfig {", "defaultConfig {\n        ndk { abiFilters 'arm64-v8a' }", 1)
    if "gguf" not in bg and "android {" in bg:
        bg = bg.replace("android {", "android {\n    androidResources { noCompress += 'gguf' }", 1)
    open(gp_path, "w").write(bg)

# 5) Modello locale GGUF negli assets (~398 MB)
assets_dir = os.path.join(root, "app/src/main/assets")
os.makedirs(assets_dir, exist_ok=True)
model_path = os.path.join(assets_dir, "model.gguf")
if not os.path.exists(model_path) or os.path.getsize(model_path) < 100_000_000:
    urls = [
        "https://huggingface.co/bartowski/Qwen2.5-0.5B-Instruct-GGUF/resolve/main/Qwen2.5-0.5B-Instruct-Q4_K_M.gguf",
        "https://huggingface.co/Qwen/Qwen2.5-0.5B-Instruct-GGUF/resolve/main/qwen2.5-0.5b-instruct-q4_k_m.gguf",
    ]
    for u in urls:
        print("Scarico modello AI locale:", u)
        try:
            subprocess.run(["curl", "-L", "--fail", "--retry", "3", "-o", model_path, u], check=True)
            if os.path.getsize(model_path) > 100_000_000: break
        except Exception as e:
            print("Tentativo fallito:", e)

# 6) nome app e id
p = os.path.join(root, "gradle.properties")
out = []
for l in open(p).read().splitlines():
    if l.startswith("app.name="): out.append("app.name=Palla VS Palla 3D")
    elif l.startswith("app.application_id="): out.append("app.application_id=com.pallavspalla.game")
    else: out.append(l)
open(p, "w").write("\n".join(out) + "\n")

# 7) NativeLoader.java + Manifest (con Bluetooth Android 12-17)
loaders = glob.glob(os.path.join(root, "app/src/main/java/**/NativeLoader.java"), recursive=True)
if not loaders:
    print("ATTENZIONE: NativeLoader.java non trovato", file=sys.stderr)
    sys.exit(1)
loader = loaders[0]
src = open(loader).read()
pkg_m = re.search(r"\bpackage\s+([\w.]+)\s*;", src)
if pkg_m:
    pkg = pkg_m.group(1)
else:
    rel = os.path.relpath(os.path.dirname(loader), os.path.join(root, "app/src/main/java"))
    pkg = rel.replace(os.sep, ".") if rel != "." else ""
service_name = (pkg + "." if pkg else ".") + "NativeLoader$AiKeepAliveService"

p = os.path.join(root, "app/src/main/AndroidManifest.xml")
m = open(p).read()
for perm in ("INTERNET", "VIBRATE", "ACCESS_NETWORK_STATE", "POST_NOTIFICATIONS", "FOREGROUND_SERVICE", "FOREGROUND_SERVICE_DATA_SYNC", "BLUETOOTH_CONNECT", "BLUETOOTH_ADVERTISE"):
    if "android.permission." + perm not in m:
        m = m.replace("<application", '    <uses-permission android:name="android.permission.' + perm + '" />\n    <application', 1)
if "BLUETOOTH_SCAN" not in m:
    m = m.replace("<application", '    <uses-permission android:name="android.permission.BLUETOOTH_SCAN" android:usesPermissionFlags="neverForLocation" />\n    <uses-permission android:name="android.permission.BLUETOOTH" android:maxSdkVersion="30" />\n    <uses-permission android:name="android.permission.BLUETOOTH_ADMIN" android:maxSdkVersion="30" />\n    <application', 1)
if "enableOnBackInvokedCallback" not in m:
    m = m.replace("<application", '<application android:enableOnBackInvokedCallback="false" android:isGame="true" android:appCategory="game"', 1)
if "AiKeepAliveService" not in m:
    m = m.replace("</application>", '    <service android:name="' + service_name + '" android:exported="false" android:foregroundServiceType="dataSync" />\n    </application>', 1)
open(p, "w").write(m)

methods = open("android/native_methods.java.txt").read()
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

dst = os.path.join(root, "app/src/main/java/com/pallavspalla/game")
os.makedirs(dst, exist_ok=True)
shutil.copy("android/GameUtils.kt", dst)
print("Patch Android + PocketPy + llama.cpp completata:", allsrc)