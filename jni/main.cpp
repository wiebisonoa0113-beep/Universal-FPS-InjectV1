#include <android/log.h>
#include <dlfcn.h>
#include <elf.h>
#include <fcntl.h>
#include <link.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <string>
#include "zygisk.hpp"

#define LOG_TAG "UniversalFpsInject"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)

// Default konfigurasi (dapat diubah di /data/adb/modules/universal_fps_inject/config.conf)
static float g_target_fps = 120.0f;
static int g_swap_interval = 0;   // 0 = lepas batas interval EGL, 1 = ikut refresh rate panel
static int g_spoof_build = 1;     // 1 = spoof Build.* untuk membuka whitelist game
static int g_hook_egl = 1;        // 1 = patch EGL & ANativeWindow_setFrameRate
static int g_wildcard = 0;        // 1 = aktif untuk semua aplikasi user non-sistem/non-keuangan
static char g_pkg[256] = {0};

typedef unsigned int EGLBoolean_t;
typedef void* EGLDisplay_t;
typedef int32_t EGLint_t;
typedef void (*FuncPtr_t)(void);

typedef EGLBoolean_t (*eglSwapInterval_fn)(EGLDisplay_t, EGLint_t);
typedef FuncPtr_t (*eglGetProcAddress_fn)(const char*);
typedef int32_t (*setFrameRate_fn)(void*, float, int8_t);
typedef int32_t (*setFrameRateStrategy_fn)(void*, float, int8_t, int8_t);

static eglSwapInterval_fn orig_eglSwapInterval = nullptr;
static eglGetProcAddress_fn orig_eglGetProcAddress = nullptr;
static setFrameRate_fn orig_setFrameRate = nullptr;
static setFrameRateStrategy_fn orig_setFrameRateStrategy = nullptr;

static std::string trim(const std::string& s) {
    size_t start = s.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) return "";
    size_t end = s.find_last_not_of(" \t\r\n");
    return s.substr(start, end - start + 1);
}

static std::string readFileFromDir(int dirfd, const char* filename) {
    int fd = openat(dirfd, filename, O_RDONLY);
    if (fd < 0) return "";
    std::string out;
    char buf[1024];
    ssize_t n;
    while ((n = read(fd, buf, sizeof(buf))) > 0) out.append(buf, (size_t)n);
    close(fd);
    return out;
}

static void loadConfig(int dirfd) {
    std::string content = readFileFromDir(dirfd, "config.conf");
    if (content.empty()) return;

    size_t pos = 0;
    while (pos < content.size()) {
        size_t nl = content.find('\n', pos);
        std::string line = (nl == std::string::npos)
            ? content.substr(pos)
            : content.substr(pos, nl - pos);
        pos = (nl == std::string::npos) ? content.size() : nl + 1;

        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;

        std::string k = trim(line.substr(0, eq));
        std::string v = trim(line.substr(eq + 1));

        if (k == "TARGET_FPS") g_target_fps = (float)atof(v.c_str());
        else if (k == "SWAP_INTERVAL") g_swap_interval = atoi(v.c_str());
        else if (k == "SPOOF_BUILD") g_spoof_build = atoi(v.c_str());
        else if (k == "HOOK_EGL") g_hook_egl = atoi(v.c_str());
        else if (k == "WILDCARD") g_wildcard = atoi(v.c_str());
    }
    if (g_target_fps < 30.0f) g_target_fps = 60.0f;
}

static bool isExcludedPkg(const std::string& base) {
    if (base == "android" ||
        base.rfind("com.android.", 0) == 0 ||
        base.rfind("com.google.android.", 0) == 0 ||
        base.rfind("com.miui.", 0) == 0 ||
        base.rfind("com.xiaomi.", 0) == 0 ||
        base == "com.termux" ||
        base.find("bank") != std::string::npos ||
        base.find("wallet") != std::string::npos ||
        base.find("dana") != std::string::npos ||
        base.find("gopay") != std::string::npos ||
        base.find("ovo") != std::string::npos) {
        return true;
    }
    return false;
}

static bool isTargetPackage(int dirfd, const char* pkg) {
    if (!pkg || !pkg[0]) return false;

    std::string base(pkg);
    size_t colon = base.find(':');
    if (colon != std::string::npos) base = base.substr(0, colon);

    if (isExcludedPkg(base)) return false;
    if (g_wildcard) return true;

    std::string content = readFileFromDir(dirfd, "target.txt");
    if (content.empty()) return false;

    size_t pos = 0;
    while (pos < content.size()) {
        size_t nl = content.find('\n', pos);
        std::string line = (nl == std::string::npos)
            ? content.substr(pos)
            : content.substr(pos, nl - pos);
        pos = (nl == std::string::npos) ? content.size() : nl + 1;

        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        if (line == "*" || line == base) return true;
    }
    return false;
}

static void initOrigSymbols() {
    void* egl = dlopen("libEGL.so", RTLD_NOW);
    if (egl) {
        if (!orig_eglSwapInterval)
            orig_eglSwapInterval = (eglSwapInterval_fn)dlsym(egl, "eglSwapInterval");
        if (!orig_eglGetProcAddress)
            orig_eglGetProcAddress = (eglGetProcAddress_fn)dlsym(egl, "eglGetProcAddress");
    }
    void* android_lib = dlopen("libandroid.so", RTLD_NOW);
    if (android_lib) {
        if (!orig_setFrameRate)
            orig_setFrameRate = (setFrameRate_fn)dlsym(android_lib, "ANativeWindow_setFrameRate");
        if (!orig_setFrameRateStrategy)
            orig_setFrameRateStrategy = (setFrameRateStrategy_fn)dlsym(android_lib, "ANativeWindow_setFrameRateWithChangeStrategy");
    }
}

static EGLBoolean_t hook_eglSwapInterval(EGLDisplay_t dpy, EGLint_t interval) {
    if (!orig_eglSwapInterval) return 0;
    EGLint_t next = (interval > g_swap_interval) ? g_swap_interval : interval;
    return orig_eglSwapInterval(dpy, next);
}

static int32_t hook_setFrameRate(void* win, float fps, int8_t compat) {
    if (!orig_setFrameRate) return 0;
    float target = (fps < g_target_fps) ? g_target_fps : fps;
    return orig_setFrameRate(win, target, compat);
}

static int32_t hook_setFrameRateStrategy(void* win, float fps, int8_t compat, int8_t strategy) {
    if (!orig_setFrameRateStrategy) return 0;
    float target = (fps < g_target_fps) ? g_target_fps : fps;
    return orig_setFrameRateStrategy(win, target, compat, strategy);
}

static FuncPtr_t hook_eglGetProcAddress(const char* name) {
    if (!orig_eglGetProcAddress) return nullptr;
    FuncPtr_t res = orig_eglGetProcAddress(name);
    if (name && strcmp(name, "eglSwapInterval") == 0 && res) {
        orig_eglSwapInterval = (eglSwapInterval_fn)res;
        return (FuncPtr_t)hook_eglSwapInterval;
    }
    return res;
}

static int getPageProt(uintptr_t addr) {
    FILE* f = fopen("/proc/self/maps", "r");
    if (!f) return PROT_READ | PROT_WRITE;
    char line[512];
    int prot = PROT_READ | PROT_WRITE;
    while (fgets(line, sizeof(line), f)) {
        unsigned long start = 0, end = 0;
        char perms[8] = {0};
        if (sscanf(line, "%lx-%lx %7s", &start, &end, perms) == 3) {
            if (addr >= (uintptr_t)start && addr < (uintptr_t)end) {
                prot = 0;
                if (perms[0] == 'r') prot |= PROT_READ;
                if (perms[1] == 'w') prot |= PROT_WRITE;
                if (perms[2] == 'x') prot |= PROT_EXEC;
                break;
            }
        }
    }
    fclose(f);
    return prot;
}

static bool patchSlot(void** slot, void* new_fn) {
    if (!slot || *slot == new_fn) return false;
    uintptr_t page_size = (uintptr_t)sysconf(_SC_PAGESIZE);
    uintptr_t page_start = (uintptr_t)slot & ~(page_size - 1);
    int orig_prot = getPageProt(page_start);

    if (mprotect((void*)page_start, page_size, orig_prot | PROT_WRITE) != 0) return false;
    *slot = new_fn;
    if ((orig_prot & PROT_WRITE) == 0) {
        mprotect((void*)page_start, page_size, orig_prot);
    }
    return true;
}

static void checkAndPatchSymbol(const char* sym, void** slot, const char* lib_name) {
    if (!sym) return;
    if (orig_eglSwapInterval && strcmp(sym, "eglSwapInterval") == 0) {
        if (patchSlot(slot, (void*)hook_eglSwapInterval))
            LOGI("Patched eglSwapInterval in %s", lib_name);
    } else if (orig_eglGetProcAddress && strcmp(sym, "eglGetProcAddress") == 0) {
        if (patchSlot(slot, (void*)hook_eglGetProcAddress))
            LOGI("Patched eglGetProcAddress in %s", lib_name);
    } else if (orig_setFrameRate && strcmp(sym, "ANativeWindow_setFrameRate") == 0) {
        if (patchSlot(slot, (void*)hook_setFrameRate))
            LOGI("Patched ANativeWindow_setFrameRate in %s", lib_name);
    } else if (orig_setFrameRateStrategy && strcmp(sym, "ANativeWindow_setFrameRateWithChangeStrategy") == 0) {
        if (patchSlot(slot, (void*)hook_setFrameRateStrategy))
            LOGI("Patched ANativeWindow_setFrameRateWithChangeStrategy in %s", lib_name);
    }
}

static uintptr_t resolveDynPtr(const struct dl_phdr_info* info, uintptr_t p) {
    ElfW(Addr) base = info->dlpi_addr;
    for (int i = 0; i < info->dlpi_phnum; i++) {
        if (info->dlpi_phdr[i].p_type != PT_LOAD) continue;
        uintptr_t seg_start = base + info->dlpi_phdr[i].p_vaddr;
        uintptr_t seg_end = seg_start + info->dlpi_phdr[i].p_memsz;
        if (p >= seg_start && p < seg_end) {
            return p;
        }
    }
    return base + p;
}

static int phdrCallback(struct dl_phdr_info* info, size_t /*size*/, void* /*data*/) {
    const char* name = info->dlpi_name;
    if (!name || !name[0]) return 0;

    if (strstr(name, "/data/app/") == nullptr) return 0;
    if (strstr(name, "libEGL") != nullptr || strstr(name, "libuniversalfps") != nullptr) return 0;

    ElfW(Addr) base = info->dlpi_addr;
    if (!base) return 0;

    ElfW(Dyn)* dyn = nullptr;
    for (int i = 0; i < info->dlpi_phnum; i++) {
        if (info->dlpi_phdr[i].p_type == PT_DYNAMIC) {
            dyn = (ElfW(Dyn)*)(base + info->dlpi_phdr[i].p_vaddr);
            break;
        }
    }
    if (!dyn) return 0;

    uintptr_t symtab_ptr = 0, strtab_ptr = 0, jmprel_ptr = 0;
    size_t pltrelsz = 0;
    int pltrel_type = 0;

    for (ElfW(Dyn)* d = dyn; d->d_tag != DT_NULL; d++) {
        switch (d->d_tag) {
            case DT_SYMTAB:   symtab_ptr = d->d_un.d_ptr; break;
            case DT_STRTAB:   strtab_ptr = d->d_un.d_ptr; break;
            case DT_JMPREL:   jmprel_ptr = d->d_un.d_ptr; break;
            case DT_PLTRELSZ: pltrelsz   = d->d_un.d_val; break;
            case DT_PLTREL:   pltrel_type = (int)d->d_un.d_val; break;
            default: break;
        }
    }
    if (!symtab_ptr || !strtab_ptr || !jmprel_ptr || pltrelsz == 0) return 0;

    auto* symtab = (ElfW(Sym)*)resolveDynPtr(info, symtab_ptr);
    auto* strtab = (const char*)resolveDynPtr(info, strtab_ptr);
    uintptr_t jmprel = resolveDynPtr(info, jmprel_ptr);

    if (pltrel_type == DT_RELA) {
        size_t count = pltrelsz / sizeof(ElfW(Rela));
        auto* rela = (ElfW(Rela)*)jmprel;
        for (size_t i = 0; i < count; i++) {
#if defined(__aarch64__)
            if (ELF64_R_TYPE(rela[i].r_info) == R_AARCH64_JUMP_SLOT) {
                uint32_t sym_idx = ELF64_R_SYM(rela[i].r_info);
                const char* sym = strtab + symtab[sym_idx].st_name;
                void** slot = (void**)(base + rela[i].r_offset);
                checkAndPatchSymbol(sym, slot, name);
            }
#endif
        }
    } else if (pltrel_type == DT_REL) {
        size_t count = pltrelsz / sizeof(ElfW(Rel));
        auto* rel = (ElfW(Rel)*)jmprel;
        for (size_t i = 0; i < count; i++) {
#if defined(__arm__)
            if (ELF32_R_TYPE(rel[i].r_info) == R_ARM_JUMP_SLOT) {
                uint32_t sym_idx = ELF32_R_SYM(rel[i].r_info);
                const char* sym = strtab + symtab[sym_idx].st_name;
                void** slot = (void**)(base + rel[i].r_offset);
                checkAndPatchSymbol(sym, slot, name);
            }
#endif
        }
    }
    return 0;
}

static void* patcherThread(void* /*arg*/) {
    initOrigSymbols();
    for (int i = 0; i < 40; i++) {
        dl_iterate_phdr(phdrCallback, nullptr);
        usleep(500000);
    }
    return nullptr;
}

static void setBuildField(JNIEnv* env, jclass cls, const char* fieldName, const char* value) {
    jfieldID fid = env->GetStaticFieldID(cls, fieldName, "Ljava/lang/String;");
    if (env->ExceptionCheck()) { env->ExceptionClear(); return; }
    if (!fid) return;
    jstring jval = env->NewStringUTF(value);
    if (!jval) return;
    env->SetStaticObjectField(cls, fid, jval);
    if (env->ExceptionCheck()) env->ExceptionClear();
    env->DeleteLocalRef(jval);
}

static void spoofBuildProps(JNIEnv* env) {
    jclass buildCls = env->FindClass("android/os/Build");
    if (!buildCls || env->ExceptionCheck()) { env->ExceptionClear(); return; }
    setBuildField(env, buildCls, "MANUFACTURER", "asus");
    setBuildField(env, buildCls, "BRAND", "asus");
    setBuildField(env, buildCls, "MODEL", "ASUS_AI2401");
    setBuildField(env, buildCls, "DEVICE", "AI2401");
    setBuildField(env, buildCls, "PRODUCT", "WW_AI2401");
    setBuildField(env, buildCls, "HARDWARE", "qcom");
    setBuildField(env, buildCls, "BOARD", "pineapple");
    setBuildField(env, buildCls, "SOC_MANUFACTURER", "QTI");
    setBuildField(env, buildCls, "SOC_MODEL", "SM8650");
    env->DeleteLocalRef(buildCls);
}

class UniversalFpsModule : public zygisk::ModuleBase {
public:
    void onLoad(zygisk::Api* api, JNIEnv* env) override {
        this->api = api;
        this->env = env;
    }

    void preAppSpecialize(zygisk::AppSpecializeArgs* args) override {
        int app_id = args->uid % 100000;
        if (app_id < 10000 || app_id >= 90000 || !args->nice_name) {
            api->setOption(zygisk::DLCLOSE_MODULE_LIBRARY);
            return;
        }

        const char* raw_pkg = env->GetStringUTFChars(args->nice_name, nullptr);
        if (!raw_pkg) {
            api->setOption(zygisk::DLCLOSE_MODULE_LIBRARY);
            return;
        }
        strncpy(g_pkg, raw_pkg, sizeof(g_pkg) - 1);
        g_pkg[sizeof(g_pkg) - 1] = '\0';
        env->ReleaseStringUTFChars(args->nice_name, raw_pkg);

        int dirfd = api->getModuleDir();
        if (dirfd < 0) {
            api->setOption(zygisk::DLCLOSE_MODULE_LIBRARY);
            return;
        }
        loadConfig(dirfd);
        is_target = isTargetPackage(dirfd, g_pkg);
        close(dirfd);

        if (!is_target) {
            api->setOption(zygisk::DLCLOSE_MODULE_LIBRARY);
        }
    }

    void postAppSpecialize(const zygisk::AppSpecializeArgs* /*args*/) override {
        if (!is_target) return;

        if (g_spoof_build) {
            spoofBuildProps(env);
        }
        if (g_hook_egl) {
            pthread_t tid;
            if (pthread_create(&tid, nullptr, patcherThread, nullptr) == 0) {
                pthread_detach(tid);
            }
        }
        LOGI("Active [%s] target=%.0f swap=%d build=%d egl=%d",
             g_pkg, g_target_fps, g_swap_interval, g_spoof_build, g_hook_egl);
    }

private:
    zygisk::Api* api = nullptr;
    JNIEnv* env = nullptr;
    bool is_target = false;
};

REGISTER_ZYGISK_MODULE(UniversalFpsModule)
