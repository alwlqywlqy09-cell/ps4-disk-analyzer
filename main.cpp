#include <SDL2/SDL.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <pthread.h>
#include <sys/time.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#ifndef DT_DIR
#define DT_DIR 4
#endif
#ifndef DT_REG
#define DT_REG 8
#endif
#ifndef DT_LNK
#define DT_LNK 10
#endif

#include <orbis/libkernel.h>
#include <orbis/UserService.h>
#include <orbis/Pad.h>
#include <orbis/SystemService.h>

extern "C" {
#define pid_t jbc_pid_t
#include "jailbreak.h"
#undef pid_t
}

static const int SCREEN_W = 1920;
static const int SCREEN_H = 1080;
static const int MAX_ITEMS = 1200;
static const int WEB_PORT = 8091;

// Categories
enum CatId {
    CAT_GAME = 0,
    CAT_PATCH,
    CAT_DLC,
    CAT_PKG,
    CAT_TEMP,
    CAT_LEFTOVER,
    CAT_SAVE,
    CAT_SYSTEM,
    CAT_OTHER,
    CAT_COUNT
};

static const char* CAT_NAME_EN[CAT_COUNT] = {
    "GAME", "PATCH", "DLC", "PKG", "TEMP", "LEFTOVER", "SAVE", "SYSTEM", "OTHER"
};
static const char* CAT_NAME_AR[CAT_COUNT] = {
    "لعبة مثبتة", "تحديث لعبة", "إضافة DLC", "ملف PKG", "ملف مؤقت/ناقص",
    "بقايا/كاش/أعطال", "ملفات حفظ", "نظام PS4", "ملفات أخرى"
};
static const char* CAT_ADVICE_AR[CAT_COUNT] = {
    "لعبة مثبتة — احذفها من إعدادات PS4 فقط إذا لم تعد تلعبها.",
    "تحديث لعبة — إذا كانت اللعبة محذوفة فهذا التحديث بقايا.",
    "إضافة DLC — تحقق من وجود اللعبة الأصلية.",
    "نسخة PKG زائدة — يمكن حذفها بأمان إذا ثبّت اللعبة مسبقاً.",
    "ملف مؤقت أو تحميل غير مكتمل (.part) — آمن للحذف.",
    "بقايا كاش أو تقرير عطل — مساحة ضائعة آمنة للتنظيف.",
    "ملف حفظ ألعاب — لا تحذفه إلا مع نسخة احتياطية.",
    "ملفات نظام — للقراءة فقط، لا تلمسها.",
    "بيانات أخرى — راجع المسار قبل الحذف."
};

struct Color3 { uint8_t r, g, b; };
static const Color3 CAT_COLOR[CAT_COUNT] = {
    { 54, 209, 255}, // GAME
    {167, 139, 250}, // PATCH
    { 96, 165, 250}, // DLC
    {245, 158,  11}, // PKG
    {239,  68,  68}, // TEMP
    {251, 113, 133}, // LEFTOVER
    { 52, 211, 153}, // SAVE
    {148, 163, 184}, // SYSTEM
    { 56, 189, 248}, // OTHER
};

struct DiskItem {
    char path[384];
    char name[160];
    char titleId[16];
    uint64_t size;
    uint8_t cat;
    uint8_t isDir;
    uint8_t safeDel;
};

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static DiskItem g_items[MAX_ITEMS];
static int g_itemCount = 0;
static uint64_t g_catBytes[CAT_COUNT];
static uint64_t g_totalScanned = 0;
static uint64_t g_reclaimable = 0;
static uint64_t g_hddFreeGB = 0;
static uint64_t g_hddTotalGB = 0;
static int g_dirsScanned = 0;
static int g_filesScanned = 0;
static bool g_scanning = false;
static bool g_scanDone = false;
static char g_scanCurPath[256] = "IDLE";
static char g_statusMsg[160] = "READY";
static char g_ps4Ip[64] = "0.0.0.0";
static bool g_unjailOk = false;
static bool g_running = true;

// UI State
static int g_viewMode = 0; // 0=LARGEST, 1=RECLAIMABLE, 2=CATEGORIES
static int g_rootFilter = 0; // 0=ALL, 1=/user/app, 2=/data, 3=/mnt/usb0
static const char* ROOT_FILTERS[4] = { "ALL", "/user/app", "/data", "/mnt/usb0" };
static int g_selected = 0;
static int g_scroll = 0;
static bool g_confirmClean = false;
static int g_cleanScroll = 0;

// ---------------------------------------------------------------------------
// Compact 5x7 Pixel Font (ASCII 32..95)
// ---------------------------------------------------------------------------
static const uint8_t FONT5X7[64][7] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00},{0x04,0x04,0x04,0x04,0x00,0x04,0x00},
    {0x0A,0x0A,0x00,0x00,0x00,0x00,0x00},{0x0A,0x1F,0x0A,0x1F,0x0A,0x00,0x00},
    {0x04,0x0F,0x14,0x0E,0x05,0x1E,0x04},{0x19,0x19,0x02,0x04,0x08,0x13,0x13},
    {0x0C,0x12,0x14,0x08,0x15,0x12,0x0D},{0x06,0x04,0x08,0x00,0x00,0x00,0x00},
    {0x02,0x04,0x08,0x08,0x08,0x04,0x02},{0x08,0x04,0x02,0x02,0x02,0x04,0x08},
    {0x00,0x04,0x15,0x0E,0x15,0x04,0x00},{0x00,0x04,0x04,0x1F,0x04,0x04,0x00},
    {0x00,0x00,0x00,0x00,0x06,0x04,0x08},{0x00,0x00,0x00,0x1F,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C},{0x01,0x02,0x02,0x04,0x08,0x08,0x10},
    {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E},{0x04,0x0C,0x04,0x04,0x04,0x04,0x0E},
    {0x0E,0x11,0x01,0x06,0x08,0x10,0x1F},{0x1F,0x02,0x04,0x02,0x01,0x11,0x0E},
    {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02},{0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E},
    {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E},{0x1F,0x01,0x02,0x04,0x08,0x08,0x08},
    {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E},{0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C},
    {0x00,0x0C,0x0C,0x00,0x0C,0x0C,0x00},{0x00,0x0C,0x0C,0x00,0x0C,0x04,0x08},
    {0x02,0x04,0x08,0x10,0x08,0x04,0x02},{0x00,0x00,0x1F,0x00,0x1F,0x00,0x00},
    {0x08,0x04,0x02,0x01,0x02,0x04,0x08},{0x0E,0x11,0x02,0x04,0x04,0x00,0x04},
    {0x0E,0x11,0x17,0x15,0x17,0x10,0x0E},{0x0E,0x11,0x11,0x1F,0x11,0x11,0x11},
    {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E},{0x0E,0x11,0x10,0x10,0x10,0x11,0x0E},
    {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C},{0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F},
    {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10},{0x0E,0x11,0x10,0x17,0x11,0x11,0x0F},
    {0x11,0x11,0x11,0x1F,0x11,0x11,0x11},{0x0E,0x04,0x04,0x04,0x04,0x04,0x0E},
    {0x07,0x02,0x02,0x02,0x02,0x12,0x0C},{0x11,0x12,0x14,0x18,0x14,0x12,0x11},
    {0x10,0x10,0x10,0x10,0x10,0x10,0x1F},{0x11,0x1B,0x15,0x15,0x11,0x11,0x11},
    {0x11,0x19,0x15,0x13,0x11,0x11,0x11},{0x0E,0x11,0x11,0x11,0x11,0x11,0x0E},
    {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10},{0x0E,0x11,0x11,0x11,0x15,0x12,0x0D},
    {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11},{0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E},
    {0x1F,0x04,0x04,0x04,0x04,0x04,0x04},{0x11,0x11,0x11,0x11,0x11,0x11,0x0E},
    {0x11,0x11,0x11,0x11,0x11,0x0A,0x04},{0x11,0x11,0x11,0x15,0x15,0x1B,0x11},
    {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11},{0x11,0x11,0x0A,0x04,0x04,0x04,0x04},
    {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F},{0x0E,0x08,0x08,0x08,0x08,0x08,0x0E},
    {0x10,0x08,0x08,0x04,0x02,0x02,0x01},{0x0E,0x02,0x02,0x02,0x02,0x02,0x0E},
    {0x04,0x0A,0x11,0x00,0x00,0x00,0x00},{0x00,0x00,0x00,0x00,0x00,0x00,0x1F},
};

static SDL_Renderer* g_ren = nullptr;

static void fillRect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    SDL_SetRenderDrawColor(g_ren, r, g, b, a);
    SDL_Rect rc = { x, y, w, h };
    SDL_RenderFillRect(g_ren, &rc);
}

static void drawRect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    SDL_SetRenderDrawColor(g_ren, r, g, b, a);
    SDL_Rect rc = { x, y, w, h };
    SDL_RenderDrawRect(g_ren, &rc);
}

static void drawText(const char* text, int x, int y, int scale, uint8_t r, uint8_t g, uint8_t b, int maxChars = 96) {
    if (!text) return;
    SDL_SetRenderDrawColor(g_ren, r, g, b, 255);
    int cx = x;
    for (int i = 0; text[i] && i < maxChars; i++) {
        char c = text[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        if (c < 32 || c > 95) c = '?';
        const uint8_t* glyph = FONT5X7[c - 32];
        for (int row = 0; row < 7; row++) {
            uint8_t bits = glyph[row];
            for (int col = 0; col < 5; col++) {
                if (bits & (1 << (4 - col))) {
                    SDL_Rect px = { cx + col * scale, y + row * scale, scale, scale };
                    SDL_RenderFillRect(g_ren, &px);
                }
            }
        }
        cx += 6 * scale;
    }
}

static void fmtBytes(uint64_t b, char* out, size_t sz) {
    const double kb = 1024.0, mb = kb * 1024.0, gb = mb * 1024.0;
    if ((double)b >= gb) snprintf(out, sz, "%.2f GB", (double)b / gb);
    else if ((double)b >= mb) snprintf(out, sz, "%.1f MB", (double)b / mb);
    else if ((double)b >= kb) snprintf(out, sz, "%.0f KB", (double)b / kb);
    else snprintf(out, sz, "%llu B", (unsigned long long)b);
}

// ---------------------------------------------------------------------------
// FreeBSD/Orbis statfs syscall (396) for exact HDD free/total GB
// ---------------------------------------------------------------------------
struct OrbisStatfs {
    uint32_t f_version;
    uint32_t f_type;
    uint64_t f_flags;
    uint64_t f_bsize;
    uint64_t f_iosize;
    uint64_t f_blocks;
    uint64_t f_bfree;
    int64_t  f_bavail;
    uint64_t f_files;
    int64_t  f_ffree;
    uint64_t f_syncwrites;
    uint64_t f_asyncwrites;
    uint64_t f_syncreads;
    uint64_t f_asyncreads;
    uint64_t f_spare[10];
    uint32_t f_namemax;
    uint32_t f_owner;
    uint64_t f_fsid;
    char     f_charspare[80];
    char     f_fstypename[16];
    char     f_mntfromname[88];
    char     f_mntonname[88];
};

static bool orbisStatfs(const char* path, OrbisStatfs* buf) {
    int64_t ret = 0;
    uint8_t carry = 0;
    asm volatile(
        "syscall\n"
        "setc %1\n"
        : "=a"(ret), "=q"(carry)
        : "0"(396), "D"(path), "S"(buf)
        : "rcx", "r11", "memory"
    );
    return (carry == 0 && ret == 0);
}

static void refreshHddStats() {
    OrbisStatfs st;
    memset(&st, 0, sizeof(st));
    if (orbisStatfs("/user", &st) && st.f_bsize > 0 && st.f_blocks > 0) {
        uint64_t total = st.f_blocks * st.f_bsize;
        uint64_t freeB = (st.f_bavail > 0 ? (uint64_t)st.f_bavail : st.f_bfree) * st.f_bsize;
        g_hddTotalGB = total / (1024ULL * 1024ULL * 1024ULL);
        g_hddFreeGB = freeB / (1024ULL * 1024ULL * 1024ULL);
    }
}

// ---------------------------------------------------------------------------
// Classification & Safe Delete Rules
// ---------------------------------------------------------------------------
static bool strEndsWith(const char* s, const char* suf) {
    size_t sl = strlen(s), xl = strlen(suf);
    if (sl < xl) return false;
    for (size_t i = 0; i < xl; i++) {
        if (tolower((unsigned char)s[sl - xl + i]) != tolower((unsigned char)suf[i])) return false;
    }
    return true;
}

static void extractTitleId(const char* path, char out[16]) {
    out[0] = '\0';
    for (int i = 0; path[i]; i++) {
        if ((strncmp(&path[i], "CUSA", 4) == 0 || strncmp(&path[i], "BREW", 4) == 0 || strncmp(&path[i], "NPXS", 4) == 0) &&
            isdigit((unsigned char)path[i + 4]) && isdigit((unsigned char)path[i + 5]) &&
            isdigit((unsigned char)path[i + 6]) && isdigit((unsigned char)path[i + 7]) &&
            isdigit((unsigned char)path[i + 8])) {
            memcpy(out, &path[i], 9);
            out[9] = '\0';
            return;
        }
    }
}

static uint8_t classifyPath(const char* path, bool isDir) {
    if (strEndsWith(path, ".part") || strEndsWith(path, ".tmp") || strEndsWith(path, ".bak") ||
        strstr(path, "/download/") || strstr(path, "/uploads/")) return CAT_TEMP;
    if (strEndsWith(path, ".dmp") || strEndsWith(path, ".core") || strEndsWith(path, ".log") ||
        strstr(path, "/cache/") || strstr(path, "/temp/")) return CAT_LEFTOVER;
    if (!isDir && strEndsWith(path, ".pkg")) {
        if (strncmp(path, "/user/app/", 10) == 0) return CAT_GAME;
        if (strncmp(path, "/user/patch/", 12) == 0) return CAT_PATCH;
        if (strncmp(path, "/user/addcont/", 14) == 0) return CAT_DLC;
        return CAT_PKG;
    }
    if (strncmp(path, "/user/app/", 10) == 0) return CAT_GAME;
    if (strncmp(path, "/user/patch/", 12) == 0) return CAT_PATCH;
    if (strncmp(path, "/user/addcont/", 14) == 0) return CAT_DLC;
    if (strstr(path, "savedata") || strstr(path, "/saves")) return CAT_SAVE;
    if (strncmp(path, "/system", 7) == 0 || strncmp(path, "/preinst", 8) == 0) return CAT_SYSTEM;
    return CAT_OTHER;
}

static bool isSafeToDelete(const char* path, uint8_t cat, bool isDir) {
    if (isDir) return false;
    bool inUserData = (strncmp(path, "/data/", 6) == 0 || strncmp(path, "/mnt/usb0/", 10) == 0);
    if (!inUserData) return false;
    if (cat == CAT_TEMP || cat == CAT_LEFTOVER || cat == CAT_PKG) return true;
    return false;
}

static int cmpItemsDesc(const void* a, const void* b) {
    const DiskItem* ia = (const DiskItem*)a;
    const DiskItem* ib = (const DiskItem*)b;
    if (ib->size > ia->size) return 1;
    if (ib->size < ia->size) return -1;
    return 0;
}

// ---------------------------------------------------------------------------
// Recursive Disk Scanner (runs in background pthread - 60 FPS UI never freezes)
// ---------------------------------------------------------------------------
static DiskItem g_tmpItems[MAX_ITEMS];
static int g_tmpCount = 0;
static uint64_t g_tmpCat[CAT_COUNT];
static int g_tmpDirs = 0;
static int g_tmpFiles = 0;

static void recordTmpItem(const char* path, const char* name, uint64_t sz, uint8_t cat, bool isDir) {
    if (g_tmpCount < MAX_ITEMS) {
        DiskItem* it = &g_tmpItems[g_tmpCount++];
        snprintf(it->path, sizeof(it->path), "%s", path);
        snprintf(it->name, sizeof(it->name), "%s", name);
        extractTitleId(path, it->titleId);
        it->size = sz;
        it->cat = cat;
        it->isDir = isDir ? 1 : 0;
        it->safeDel = isSafeToDelete(path, cat, isDir) ? 1 : 0;
    } else if (sz > g_tmpItems[MAX_ITEMS - 1].size) {
        // Keep largest items even if there are >1200 files
        int minIdx = 0;
        uint64_t minSz = g_tmpItems[0].size;
        for (int i = 1; i < MAX_ITEMS; i++) {
            if (g_tmpItems[i].size < minSz) { minSz = g_tmpItems[i].size; minIdx = i; }
        }
        if (sz > minSz) {
            DiskItem* it = &g_tmpItems[minIdx];
            snprintf(it->path, sizeof(it->path), "%s", path);
            snprintf(it->name, sizeof(it->name), "%s", name);
            extractTitleId(path, it->titleId);
            it->size = sz;
            it->cat = cat;
            it->isDir = isDir ? 1 : 0;
            it->safeDel = isSafeToDelete(path, cat, isDir) ? 1 : 0;
        }
    }
}

static uint64_t scanDirRec(const char* dirPath, int depth) {
    if (depth > 5 || !g_running) return 0;
    DIR* d = opendir(dirPath);
    if (!d) return 0;

    pthread_mutex_lock(&g_lock);
    snprintf(g_scanCurPath, sizeof(g_scanCurPath), "%s", dirPath);
    g_tmpDirs++;
    g_dirsScanned = g_tmpDirs;
    pthread_mutex_unlock(&g_lock);

    uint64_t total = 0;
    struct dirent* ent;
    while ((ent = readdir(d)) != nullptr && g_running) {
        if (ent->d_name[0] == '.' && (ent->d_name[1] == '\0' || (ent->d_name[1] == '.' && ent->d_name[2] == '\0')))
            continue;
        // Skip symlinks (e.g. WinePS4 dosdevices/z: -> /) and virtual /dev block devices
        if (ent->d_type == DT_LNK) continue;
        if (strcasecmp(ent->d_name, "dosdevices") == 0 || strcasecmp(ent->d_name, "dev") == 0) continue;

        char full[512];
        snprintf(full, sizeof(full), "%s/%s", dirPath, ent->d_name);
        if (strstr(full, "/dosdevices/") || strstr(full, "/dev/da") || strstr(full, ".crypt")) continue;

        bool isDir = (ent->d_type == DT_DIR);
        if (!isDir && ent->d_type != DT_REG) {
            // Skip unknown/special nodes safely without following symlinked directories
            continue;
        }

        if (isDir) {
            uint64_t sub = scanDirRec(full, depth + 1);
            total += sub;
            if (depth <= 2 && sub >= 1024ULL * 1024ULL) {
                recordTmpItem(full, ent->d_name, sub, classifyPath(full, true), true);
            }
        } else {
            uint64_t fsz = 0;
            int fd = open(full, O_RDONLY);
            if (fd >= 0) {
                off_t s = lseek(fd, 0, SEEK_END);
                if (s > 0) fsz = (uint64_t)s;
                close(fd);
            }
            total += fsz;
            uint8_t cat = classifyPath(full, false);
            g_tmpCat[cat] += fsz;
            g_tmpFiles++;
            if (fsz >= 512ULL * 1024ULL || cat == CAT_TEMP || cat == CAT_LEFTOVER || cat == CAT_PKG) {
                recordTmpItem(full, ent->d_name, fsz, cat, false);
            }
        }
    }
    closedir(d);
    return total;
}

static void* scanThreadFn(void*) {
    pthread_mutex_lock(&g_lock);
    g_scanning = true;
    g_scanDone = false;
    snprintf(g_statusMsg, sizeof(g_statusMsg), "SCANNING PS4 STORAGE...");
    pthread_mutex_unlock(&g_lock);

    g_tmpCount = 0;
    g_tmpDirs = 0;
    g_tmpFiles = 0;
    memset(g_tmpCat, 0, sizeof(g_tmpCat));

    const char* roots[] = { "/user/app", "/user/patch", "/user/addcont", "/user/download", "/data", "/mnt/usb0" };
    uint64_t grandTotal = 0;
    for (int i = 0; i < 6 && g_running; i++) {
        grandTotal += scanDirRec(roots[i], 0);
    }

    qsort(g_tmpItems, (size_t)g_tmpCount, sizeof(DiskItem), cmpItemsDesc);
    refreshHddStats();

    pthread_mutex_lock(&g_lock);
    memcpy(g_items, g_tmpItems, (size_t)g_tmpCount * sizeof(DiskItem));
    g_itemCount = g_tmpCount;
    memcpy(g_catBytes, g_tmpCat, sizeof(g_tmpCat));
    g_totalScanned = grandTotal;
    g_reclaimable = g_tmpCat[CAT_PKG] + g_tmpCat[CAT_TEMP] + g_tmpCat[CAT_LEFTOVER];
    g_dirsScanned = g_tmpDirs;
    g_filesScanned = g_tmpFiles;
    g_scanning = false;
    g_scanDone = true;
    g_selected = 0;
    g_scroll = 0;
    snprintf(g_scanCurPath, sizeof(g_scanCurPath), "DONE");
    snprintf(g_statusMsg, sizeof(g_statusMsg), "SCAN COMPLETE (%d FILES)", g_filesScanned);
    pthread_mutex_unlock(&g_lock);
    return nullptr;
}

static void startBackgroundScan() {
    pthread_mutex_lock(&g_lock);
    bool busy = g_scanning;
    pthread_mutex_unlock(&g_lock);
    if (busy) return;
    pthread_t tid;
    if (pthread_create(&tid, nullptr, scanThreadFn, nullptr) == 0) {
        pthread_detach(tid);
    }
}

// ---------------------------------------------------------------------------
// Networking & Live RTL Arabic Web Report Server (http://<PS4-IP>:8091)
// ---------------------------------------------------------------------------
typedef int (*NetInitFn)(void);
typedef int (*NetCtlInitFn)(void);
typedef int (*NetCtlGetInfoFn)(int code, void* info);

static void initNetworkAndGetIp() {
    int netMod = sceKernelLoadStartModule("/system/common/lib/libSceNet.sprx", 0, nullptr, 0, nullptr, nullptr);
    if (netMod < 0) netMod = sceKernelLoadStartModule("libSceNet.sprx", 0, nullptr, 0, nullptr, nullptr);
    if (netMod >= 0) {
        void* sInit = nullptr;
        sceKernelDlsym(netMod, "sceNetInit", &sInit);
        if (sInit) ((NetInitFn)sInit)();
    }
    int ctlMod = sceKernelLoadStartModule("/system/common/lib/libSceNetCtl.sprx", 0, nullptr, 0, nullptr, nullptr);
    if (ctlMod < 0) ctlMod = sceKernelLoadStartModule("libSceNetCtl.sprx", 0, nullptr, 0, nullptr, nullptr);
    if (ctlMod >= 0) {
        void *sCtlInit = nullptr, *sGetInfo = nullptr;
        sceKernelDlsym(ctlMod, "sceNetCtlInit", &sCtlInit);
        sceKernelDlsym(ctlMod, "sceNetCtlGetInfo", &sGetInfo);
        if (sCtlInit) ((NetCtlInitFn)sCtlInit)();
        if (sGetInfo) {
            char infoBuf[256]; // Safe 256-byte union buffer
            memset(infoBuf, 0, sizeof(infoBuf));
            if (((NetCtlGetInfoFn)sGetInfo)(14 /* IP_ADDRESS */, infoBuf) == 0 && infoBuf[0]) {
                snprintf(g_ps4Ip, sizeof(g_ps4Ip), "%s", infoBuf);
            }
        }
    }
}

static void sendHttp(int cfd, const char* status, const char* ctype, const char* body, size_t len) {
    char hdr[320];
    int hl = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nAccess-Control-Allow-Origin: *\r\nConnection: close\r\n\r\n",
        status, ctype, len);
    send(cfd, hdr, (size_t)hl, 0);
    size_t sent = 0;
    while (sent < len) {
        ssize_t w = send(cfd, body + sent, len - sent, 0);
        if (w <= 0) break;
        sent += (size_t)w;
    }
}

static void executeCleanAllSafe(int* outDeleted, uint64_t* outFreedBytes);

static void* webThreadFn(void*) {
    int sfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sfd < 0) return nullptr;
    int yes = 1;
    setsockopt(sfd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_port = htons(WEB_PORT);
    sin.sin_addr.s_addr = INADDR_ANY;
    if (bind(sfd, (struct sockaddr*)&sin, sizeof(sin)) != 0 || listen(sfd, 8) != 0) {
        close(sfd);
        return nullptr;
    }

    while (g_running) {
        struct timeval tv; tv.tv_sec = 0; tv.tv_usec = 250000;
        fd_set rfds; FD_ZERO(&rfds); FD_SET(sfd, &rfds);
        if (select(sfd + 1, &rfds, nullptr, nullptr, &tv) <= 0) continue;

        int cfd = accept(sfd, nullptr, nullptr);
        if (cfd < 0) continue;
        char req[1024];
        ssize_t n = recv(cfd, req, sizeof(req) - 1, 0);
        if (n <= 0) { close(cfd); continue; }
        req[n] = '\0';

        if (strncmp(req, "GET /api/data", 13) == 0) {
            static char json[131072];
            pthread_mutex_lock(&g_lock);
            size_t pos = 0;
            pos += (size_t)snprintf(json + pos, sizeof(json) - pos,
                "{\"scanning\":%s,\"hdd_free\":%llu,\"hdd_total\":%llu,\"total\":%llu,\"reclaim\":%llu,\"dirs\":%d,\"files\":%d,\"cur\":\"%s\",\"cats\":[",
                g_scanning ? "true" : "false",
                (unsigned long long)g_hddFreeGB, (unsigned long long)g_hddTotalGB,
                (unsigned long long)g_totalScanned, (unsigned long long)g_reclaimable,
                g_dirsScanned, g_filesScanned, g_scanCurPath);
            for (int c = 0; c < CAT_COUNT; c++) {
                pos += (size_t)snprintf(json + pos, sizeof(json) - pos,
                    "%s{\"name\":\"%s\",\"bytes\":%llu,\"advice\":\"%s\"}",
                    c ? "," : "", CAT_NAME_AR[c], (unsigned long long)g_catBytes[c], CAT_ADVICE_AR[c]);
            }
            pos += (size_t)snprintf(json + pos, sizeof(json) - pos, "],\"items\":[");
            int limit = g_itemCount < 350 ? g_itemCount : 350;
            for (int i = 0; i < limit && pos < sizeof(json) - 600; i++) {
                DiskItem* it = &g_items[i];
                pos += (size_t)snprintf(json + pos, sizeof(json) - pos,
                    "%s{\"name\":\"%s\",\"path\":\"%s\",\"size\":%llu,\"cat\":%d,\"tid\":\"%s\",\"dir\":%d,\"safe\":%d}",
                    i ? "," : "", it->name, it->path, (unsigned long long)it->size,
                    (int)it->cat, it->titleId, (int)it->isDir, (int)it->safeDel);
            }
            pos += (size_t)snprintf(json + pos, sizeof(json) - pos, "]}");
            pthread_mutex_unlock(&g_lock);
            sendHttp(cfd, "200 OK", "application/json; charset=utf-8", json, pos);
        } else if (strncmp(req, "POST /api/rescan", 16) == 0) {
            startBackgroundScan();
            const char* ok = "{\"ok\":true}";
            sendHttp(cfd, "200 OK", "application/json", ok, strlen(ok));
        } else if (strncmp(req, "POST /api/clean_all", 19) == 0) {
            int del = 0; uint64_t freed = 0;
            executeCleanAllSafe(&del, &freed);
            char resp[128];
            int rl = snprintf(resp, sizeof(resp), "{\"ok\":true,\"deleted\":%d,\"freed\":%llu}", del, (unsigned long long)freed);
            sendHttp(cfd, "200 OK", "application/json", resp, (size_t)rl);
        } else {
            static const char* html =
                "<!DOCTYPE html><html lang='ar' dir='rtl'><head><meta charset='utf-8'>"
                "<meta name='viewport' content='width=device-width,initial-scale=1'>"
                "<title>PS4 Disk Analyzer</title>"
                "<style>body{margin:0;padding:14px;background:#060c18;color:#eef4ff;font-family:system-ui,sans-serif}"
                ".c{background:#0e192e;border:1px solid #1e355c;border-radius:14px;padding:14px;margin-bottom:12px}"
                "h1{margin:0;color:#36d1ff;font-size:20px}h2{margin:0 0 10px;color:#34d399;font-size:14px}"
                ".g{display:grid;grid-template-columns:1fr 1fr;gap:8px}.k{background:#091224;padding:10px;border-radius:10px}"
                ".v{font-size:20px;font-weight:800;margin-top:3px}.m{font-size:11px;color:#8fa8cf}"
                "button{background:#1692d8;color:#041222;border:0;border-radius:10px;padding:10px 14px;font-weight:800}"
                ".r{display:flex;justify-content:space-between;gap:8px;padding:9px 0;border-bottom:1px solid #172a4a;font-size:13px}"
                ".p{direction:ltr;text-align:left;font-size:10px;color:#8fa8cf;word-break:break-all}</style></head><body>"
                "<div class='c'><h1>PS4 Disk Analyzer</h1><div class='m' id='st'>جاري التحميل...</div>"
                "<div class='g' style='margin-top:10px'>"
                "<div class='k'><div class='m'>مساحة الهارد الفارغة</div><div class='v' id='hf'>-</div></div>"
                "<div class='k'><div class='m'>مساحة قابلة للاسترداد</div><div class='v' style='color:#f59e0b' id='rc'>-</div></div></div>"
                "<div class='g' style='margin-top:10px'><button onclick='rescan()'>إعادة الفحص الآن</button><button style='background:#f59e0b;color:#041222' onclick='cleanAll()'>تنظيف المساحة القابلة للاسترداد</button></div></div>"
                "<div class='c'><h2>توزيع المساحة حسب النوع</h2><div id='cs'></div></div>"
                "<div class='c'><h2>أكبر الملفات والمجلدات</h2><div id='is'></div></div>"
                "<script>"
                "function fmt(b){let n=+b||0,u=['B','KB','MB','GB','TB'],i=0;while(n>=1024&&i<4){n/=1024;i++}return i?n.toFixed(2)+' '+u[i]:n+' B'}"
                "async function rescan(){await fetch('/api/rescan',{method:'POST'});load()}async function cleanAll(){const d=await(await fetch('/api/data')).json();const safe=d.items.filter(x=>x.safe&&!x.dir);if(!safe.length){alert('لا توجد ملفات آمنة للحذف.');return;}const list=safe.map(x=>'- '+fmt(x.size)+'  '+x.path).join('\n');if(!confirm('سيتم حذف '+safe.length+' ملف (الإجمالي: '+fmt(d.reclaim)+'):\n\n'+list+'\n\nهل تريد المتابعة؟'))return;const r=await(await fetch('/api/clean_all',{method:'POST'})).json();alert('تم حذف '+r.deleted+' ملف وتوفير '+fmt(r.freed));load()}"
                "async function load(){try{const d=await(await fetch('/api/data')).json();"
                "document.getElementById('st').textContent=d.scanning?('جاري الفحص: '+d.cur):('مكتمل: '+d.files+' ملف / '+d.dirs+' مجلد');"
                "document.getElementById('hf').textContent=d.hdd_free+' / '+d.hdd_total+' GB';"
                "document.getElementById('rc').textContent=fmt(d.reclaim);"
                "document.getElementById('cs').innerHTML=d.cats.filter(c=>c.bytes>0).map(c=>`<div class='r'><div><b>${c.name}</b><div class='m'>${c.advice}</div></div><b>${fmt(c.bytes)}</b></div>`).join('');"
                "document.getElementById('is').innerHTML=d.items.map(x=>`<div class='r'><div><b>${x.dir?'📁':'📄'} ${x.name}</b> ${x.tid?('['+x.tid+']'):''}<div class='p'>${x.path}</div><div class='m'>${(d.cats[x.cat]||{}).name||''}${x.safe?' · آمن للحذف':''}</div></div><b style='white-space:nowrap'>${fmt(x.size)}</b></div>`).join('');"
                "}catch(e){}}load();setInterval(load,2500);</script></body></html>";
            sendHttp(cfd, "200 OK", "text/html; charset=utf-8", html, strlen(html));
        }
        close(cfd);
    }
    close(sfd);
    return nullptr;
}

// ---------------------------------------------------------------------------
// Filtered View Helper
// ---------------------------------------------------------------------------
static int collectSafeIndices(int* outIdx, int maxOut, uint64_t* outTotalBytes) {
    int count = 0;
    uint64_t sum = 0;
    for (int i = 0; i < g_itemCount && count < maxOut; i++) {
        if (g_items[i].safeDel && !g_items[i].isDir) {
            outIdx[count++] = i;
            sum += g_items[i].size;
        }
    }
    if (outTotalBytes) *outTotalBytes = sum;
    return count;
}

static void executeCleanAllSafe(int* outDeleted, uint64_t* outFreedBytes) {
    int delCount = 0;
    uint64_t freed = 0;
    pthread_mutex_lock(&g_lock);
    int w = 0;
    for (int i = 0; i < g_itemCount; i++) {
        DiskItem* it = &g_items[i];
        if (it->safeDel && !it->isDir) {
            if (unlink(it->path) == 0) {
                delCount++;
                freed += it->size;
                g_catBytes[it->cat] = (g_catBytes[it->cat] >= it->size) ? (g_catBytes[it->cat] - it->size) : 0;
                g_reclaimable = (g_reclaimable >= it->size) ? (g_reclaimable - it->size) : 0;
                g_totalScanned = (g_totalScanned >= it->size) ? (g_totalScanned - it->size) : 0;
                continue; // Drop from list
            }
        }
        if (w != i) g_items[w] = g_items[i];
        w++;
    }
    g_itemCount = w;
    if (g_selected >= g_itemCount) g_selected = g_itemCount > 0 ? g_itemCount - 1 : 0;
    refreshHddStats();
    char fstr[32]; fmtBytes(freed, fstr, sizeof(fstr));
    snprintf(g_statusMsg, sizeof(g_statusMsg), "CLEANED %d FILES (%s)", delCount, fstr);
    pthread_mutex_unlock(&g_lock);
    if (outDeleted) *outDeleted = delCount;
    if (outFreedBytes) *outFreedBytes = freed;
}

static int getFilteredIndices(int* outIdx, int maxOut) {
    int count = 0;
    const char* rf = ROOT_FILTERS[g_rootFilter];
    for (int i = 0; i < g_itemCount && count < maxOut; i++) {
        const DiskItem* it = &g_items[i];
        if (g_viewMode == 1 && !it->safeDel) continue;
        if (g_rootFilter != 0 && strncmp(it->path, rf, strlen(rf)) != 0) continue;
        outIdx[count++] = i;
    }
    return count;
}

// ---------------------------------------------------------------------------
// Render 1920x1080 TV UI
// ---------------------------------------------------------------------------
static void renderUi() {
    fillRect(0, 0, SCREEN_W, SCREEN_H, 6, 12, 24);
    fillRect(0, 0, SCREEN_W, 92, 12, 24, 44);
    fillRect(0, 92, SCREEN_W, 3, 54, 209, 255);

    drawText("PS4 DISK ANALYZER", 56, 26, 4, 54, 209, 255);
    drawText("V01.00", 510, 36, 2, 52, 211, 153);

    char urlBuf[128];
    snprintf(urlBuf, sizeof(urlBuf), "WEB REPORT: HTTP://%s:%d", g_ps4Ip, WEB_PORT);
    drawText(urlBuf, 1180, 32, 2, 245, 158, 11);

    pthread_mutex_lock(&g_lock);

    // KPI Cards
    char b1[64], b2[64], b3[64], b4[64];
    snprintf(b1, sizeof(b1), "%llu / %llu GB", (unsigned long long)g_hddFreeGB, (unsigned long long)g_hddTotalGB);
    fmtBytes(g_totalScanned, b2, sizeof(b2));
    fmtBytes(g_reclaimable, b3, sizeof(b3));
    snprintf(b4, sizeof(b4), "%d / %d", g_filesScanned, g_dirsScanned);

    const char* kl[4] = { "HDD FREE / TOTAL", "SCANNED TOTAL", "RECLAIMABLE (SAFE)", "FILES / DIRS" };
    const char* kv[4] = { b1, b2, b3, b4 };
    Color3 kc[4] = { {54,209,255}, {238,244,255}, {245,158,11}, {52,211,153} };
    for (int i = 0; i < 4; i++) {
        int cx = 56 + i * 462;
        fillRect(cx, 118, 434, 108, 14, 25, 46);
        drawRect(cx, 118, 434, 108, 30, 53, 92);
        drawText(kl[i], cx + 20, 134, 2, 143, 168, 207);
        drawText(kv[i], cx + 20, 166, 3, kc[i].r, kc[i].g, kc[i].b);
    }

    // Tabs / Filter line
    const char* modeNames[3] = { "LARGEST", "SAFE TO CLEAN", "CATEGORIES" };
    char barTxt[160];
    snprintf(barTxt, sizeof(barTxt), "VIEW: %s   -   ROOT: %s   -   UNJAIL: %s   -   %s",
        modeNames[g_viewMode], ROOT_FILTERS[g_rootFilter], g_unjailOk ? "OK" : "ERR", g_statusMsg);
    drawText(barTxt, 56, 246, 2, 180, 205, 240, 110);

    // Main Content Box
    fillRect(56, 282, 1808, 694, 11, 20, 38);
    drawRect(56, 282, 1808, 694, 30, 53, 92);

    if (g_viewMode == 2) {
        // Categories Breakdown
        uint64_t maxC = 1;
        for (int c = 0; c < CAT_COUNT; c++) if (g_catBytes[c] > maxC) maxC = g_catBytes[c];
        for (int c = 0; c < CAT_COUNT; c++) {
            int ry = 312 + c * 70;
            char sz[32]; fmtBytes(g_catBytes[c], sz, sizeof(sz));
            drawText(CAT_NAME_EN[c], 90, ry + 8, 3, CAT_COLOR[c].r, CAT_COLOR[c].g, CAT_COLOR[c].b);
            drawText(sz, 360, ry + 8, 3, 238, 244, 255);
            fillRect(620, ry + 10, 1190, 26, 18, 32, 58);
            int bw = (int)((double)g_catBytes[c] / (double)maxC * 1190.0);
            if (bw > 0) fillRect(620, ry + 10, bw, 26, CAT_COLOR[c].r, CAT_COLOR[c].g, CAT_COLOR[c].b);
        }
    } else {
        static int fIdx[MAX_ITEMS];
        int fCount = getFilteredIndices(fIdx, MAX_ITEMS);
        if (g_selected >= fCount) g_selected = fCount > 0 ? fCount - 1 : 0;
        if (g_selected < g_scroll) g_scroll = g_selected;
        const int vis = 12;
        if (g_selected >= g_scroll + vis) g_scroll = g_selected - vis + 1;

        uint64_t maxSz = (fCount > 0 && g_items[fIdx[0]].size > 0) ? g_items[fIdx[0]].size : 1;
        for (int r = 0; r < vis && (g_scroll + r) < fCount; r++) {
            int idx = fIdx[g_scroll + r];
            const DiskItem* it = &g_items[idx];
            int ry = 298 + r * 55;
            bool sel = ((g_scroll + r) == g_selected);
            if (sel) {
                fillRect(70, ry, 1780, 48, 24, 52, 92);
                drawRect(70, ry, 1780, 48, 54, 209, 255);
            }
            char sz[32]; fmtBytes(it->size, sz, sizeof(sz));
            Color3 cc = CAT_COLOR[it->cat];
            drawText(sz, 88, ry + 13, 2, cc.r, cc.g, cc.b);
            drawText(CAT_NAME_EN[it->cat], 260, ry + 13, 2, cc.r, cc.g, cc.b, 10);
            drawText(it->safeDel ? "[SAFE]" : "      ", 420, ry + 13, 2, 245, 158, 11, 6);
            drawText(it->path, 520, ry + 13, 2, sel ? 255 : 210, sel ? 255 : 225, sel ? 255 : 245, 68);
            int bw = (int)((double)it->size / (double)maxSz * 120.0);
            if (bw > 0) fillRect(1720, ry + 18, bw, 12, cc.r, cc.g, cc.b);
        }
        if (fCount == 0) {
            drawText(g_scanning ? "SCANNING... PLEASE WAIT" : "NO ITEMS FOUND", 700, 600, 3, 143, 168, 207);
        }
    }

    pthread_mutex_unlock(&g_lock);

    // Confirm Delete ALL Reclaimable Preview Modal (R2)
    if (g_confirmClean) {
        pthread_mutex_lock(&g_lock);
        static int sIdx[MAX_ITEMS];
        uint64_t sumB = 0;
        int sCount = collectSafeIndices(sIdx, MAX_ITEMS, &sumB);
        fillRect(140, 130, 1640, 820, 10, 18, 34, 250);
        drawRect(140, 130, 1640, 820, 245, 158, 11);
        drawRect(142, 132, 1636, 816, 245, 158, 11);
        fillRect(140, 130, 1640, 84, 46, 28, 8);
        drawText("CONFIRM CLEAN ALL RECLAIMABLE FILES", 180, 158, 3, 245, 158, 11);

        char hdrInfo[128], sumStr[32];
        fmtBytes(sumB, sumStr, sizeof(sumStr));
        snprintf(hdrInfo, sizeof(hdrInfo), "WILL DELETE %d FILES  -  TOTAL TO FREE: %s", sCount, sumStr);
        drawText(hdrInfo, 180, 236, 2, 255, 215, 120);

        if (sCount == 0) {
            drawText("NO SAFE-TO-DELETE FILES FOUND.", 660, 520, 3, 52, 211, 153);
        } else {
            const int mvis = 11;
            if (g_cleanScroll > sCount - mvis) g_cleanScroll = (sCount > mvis) ? (sCount - mvis) : 0;
            if (g_cleanScroll < 0) g_cleanScroll = 0;
            for (int r = 0; r < mvis && (g_cleanScroll + r) < sCount; r++) {
                const DiskItem* it = &g_items[sIdx[g_cleanScroll + r]];
                int ry = 290 + r * 52;
                if (r % 2 == 0) fillRect(175, ry - 4, 1570, 44, 16, 28, 50);
                char sz[32]; fmtBytes(it->size, sz, sizeof(sz));
                drawText(sz, 192, ry + 8, 2, 245, 158, 11);
                drawText(CAT_NAME_EN[it->cat], 360, ry + 8, 2, 251, 113, 133, 10);
                drawText(it->path, 520, ry + 8, 2, 230, 240, 255, 76);
            }
        }
        fillRect(140, 872, 1640, 78, 18, 26, 44);
        drawText("UP/DOWN: REVIEW LIST     X: CONFIRM DELETE ALL     O: CANCEL", 280, 902, 2, 255, 230, 140);
        pthread_mutex_unlock(&g_lock);
    }

    // Footer Controls
    fillRect(0, 998, SCREEN_W, 82, 10, 20, 36);
    fillRect(0, 998, SCREEN_W, 2, 30, 53, 92);
    drawText("UP/DN: SCROLL  X: RESCAN  TRI: VIEW  L1/R1: ROOT  SQ: DEL 1  R2: CLEAN ALL  OPTIONS: EXIT", 44, 1028, 2, 190, 215, 250, 120);

    SDL_RenderPresent(g_ren);
}

static bool doUnjailSafe() {
    struct jbc_cred cr;
    memset(&cr, 0, sizeof(cr));
    if (jbc_get_cred(&cr) != 0) return false;
    jbc_jailbreak_cred(&cr);
    cr.jdir = 0;
    cr.sceProcType = 0x3800000000000010ULL;
    cr.sonyCred = 0x40001c0000000000ULL;
    cr.sceProcCap = 0x900000000000ff00ULL;
    return (jbc_set_cred(&cr) == 0);
}

static void* netInitAndWebThreadFn(void*) {
    initNetworkAndGetIp();
    webThreadFn(nullptr);
    return nullptr;
}

int main(int argc, char* argv[]) {
    (void)argc; (void)argv;

    // 1. Escape PS4 Sandbox using proven NEXORA libjbc sequence
    g_unjailOk = doUnjailSafe();

    // 2. Init UserService & DualShock 4 Pad (exact proven NEXORA order)
    sceUserServiceInitialize(nullptr);
    int32_t userId = 0;
    sceUserServiceGetInitialUser(&userId);
    scePadInit();
    int32_t pad = scePadOpen(userId, 0, 0, nullptr);

    // 3. Start SDL2 Video with SOFTWARE renderer (fixes OpenOrbis PS4 black screen!)
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        sceSystemServiceLoadExec("exit", nullptr);
        return 1;
    }
    SDL_Window* win = SDL_CreateWindow("PS4 Disk Analyzer", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, SCREEN_W, SCREEN_H, SDL_WINDOW_SHOWN);
    if (!win) {
        sceSystemServiceLoadExec("exit", nullptr);
        return 1;
    }
    g_ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    if (!g_ren) g_ren = SDL_CreateRenderer(win, -1, 0);
    if (!g_ren) {
        sceSystemServiceLoadExec("exit", nullptr);
        return 1;
    }

    // Draw first frame immediately so TV never shows a black screen
    refreshHddStats();
    renderUi();

    // 4. Launch Background Threads (Scanner + Net/Web Report Server) AFTER UI is visible
    startBackgroundScan();
    pthread_t webTid;
    if (pthread_create(&webTid, nullptr, netInitAndWebThreadFn, nullptr) == 0) {
        pthread_detach(webTid);
    }

    uint32_t prevBtns = 0;
    uint32_t lastMoveTick = 0;

    while (g_running) {
        OrbisPadData pdata;
        memset(&pdata, 0, sizeof(pdata));
        uint32_t btns = 0;
        if (pad >= 0 && scePadReadState(pad, &pdata) == 0) {
            btns = pdata.buttons;
        }
        uint32_t pressed = btns & (~prevBtns);
        uint32_t now = SDL_GetTicks();

        if (pressed & ORBIS_PAD_BUTTON_OPTIONS) break;

        if (g_confirmClean) {
            bool mUp = (btns & ORBIS_PAD_BUTTON_UP) || (pdata.leftStick.y < 60);
            bool mDn = (btns & ORBIS_PAD_BUTTON_DOWN) || (pdata.leftStick.y > 195);
            if ((pressed & ORBIS_PAD_BUTTON_UP) || (mUp && now - lastMoveTick > 95)) {
                if (g_cleanScroll > 0) g_cleanScroll--;
                lastMoveTick = now;
            }
            if ((pressed & ORBIS_PAD_BUTTON_DOWN) || (mDn && now - lastMoveTick > 95)) {
                g_cleanScroll++;
                lastMoveTick = now;
            }
            if ((pressed & ORBIS_PAD_BUTTON_CIRCLE) || (pressed & ORBIS_PAD_BUTTON_R2)) {
                g_confirmClean = false;
            } else if (pressed & ORBIS_PAD_BUTTON_CROSS) {
                g_confirmClean = false;
                int del = 0; uint64_t freed = 0;
                executeCleanAllSafe(&del, &freed);
            }
            prevBtns = btns;
            renderUi();
            SDL_Delay(16);
            continue;
        }

        if (pressed & ORBIS_PAD_BUTTON_R2) { g_confirmClean = true; g_cleanScroll = 0; }
        if (pressed & ORBIS_PAD_BUTTON_CROSS) startBackgroundScan();
        if (pressed & ORBIS_PAD_BUTTON_TRIANGLE) { g_viewMode = (g_viewMode + 1) % 3; g_selected = 0; g_scroll = 0; }
        if (pressed & ORBIS_PAD_BUTTON_L1) { g_rootFilter = (g_rootFilter + 3) % 4; g_selected = 0; g_scroll = 0; }
        if (pressed & ORBIS_PAD_BUTTON_R1) { g_rootFilter = (g_rootFilter + 1) % 4; g_selected = 0; g_scroll = 0; }

        // Safe delete (Square) - ONLY .part/.tmp/.dmp/.core/.pkg in /data or /mnt/usb0
        if (pressed & ORBIS_PAD_BUTTON_SQUARE) {
            pthread_mutex_lock(&g_lock);
            static int fIdx[MAX_ITEMS];
            int fCount = getFilteredIndices(fIdx, MAX_ITEMS);
            if (g_viewMode != 2 && g_selected >= 0 && g_selected < fCount) {
                DiskItem* it = &g_items[fIdx[g_selected]];
                if (it->safeDel && !it->isDir && unlink(it->path) == 0) {
                    snprintf(g_statusMsg, sizeof(g_statusMsg), "DELETED: %s", it->name);
                    g_reclaimable = (g_reclaimable >= it->size) ? (g_reclaimable - it->size) : 0;
                    g_catBytes[it->cat] = (g_catBytes[it->cat] >= it->size) ? (g_catBytes[it->cat] - it->size) : 0;
                    for (int k = fIdx[g_selected] + 1; k < g_itemCount; k++) g_items[k - 1] = g_items[k];
                    g_itemCount--;
                    refreshHddStats();
                } else {
                    snprintf(g_statusMsg, sizeof(g_statusMsg), "PROTECTED OR DELETE FAILED");
                }
            }
            pthread_mutex_unlock(&g_lock);
        }

        // Smooth scroll (D-pad + Left Stick with repeat)
        bool moveUp = (btns & ORBIS_PAD_BUTTON_UP) || (pdata.leftStick.y < 60);
        bool moveDn = (btns & ORBIS_PAD_BUTTON_DOWN) || (pdata.leftStick.y > 195);
        if ((pressed & ORBIS_PAD_BUTTON_UP) || (moveUp && now - lastMoveTick > 95)) {
            if (g_selected > 0) g_selected--;
            lastMoveTick = now;
        }
        if ((pressed & ORBIS_PAD_BUTTON_DOWN) || (moveDn && now - lastMoveTick > 95)) {
            g_selected++;
            lastMoveTick = now;
        }

        prevBtns = btns;
        renderUi();
        SDL_Delay(16);
    }

    g_running = false;
    SDL_DestroyRenderer(g_ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    sceSystemServiceLoadExec("exit", nullptr);
    return 0;
}
