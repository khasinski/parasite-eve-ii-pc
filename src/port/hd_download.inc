/* Desktop mod installer adapted from parasite-eve-pc/src/main/boot/main.c. */
#include <ctype.h>
#include <cJSON.h>
#include <miniz.h>

/* Versioned desktop background packs. Only a fully verified staging directory
 * can replace the active pointer; failed/cancelled downloads keep the old pack. */
/* curl imports WinSock and WinAPI; keep their historical typedefs separate
 * from the original PS1 types used throughout this translation unit. */
#ifdef _WIN32
#define RECT HostWinRect
#define byte HostWinByte
#define u_long HostWinULong
#ifdef __MINGW32__
/* MinGW deliberately undefines u_long in _bsd_types.h. Supply its socket
 * aliases here so it cannot replace the game's pointer-width word. */
#ifndef _BSDTYPES_DEFINED
#define _BSDTYPES_DEFINED
typedef unsigned int u_int;
typedef unsigned long HostWinULong;
typedef unsigned long long u_int64;
#endif
#endif
#endif
#include <curl/curl.h>
#ifdef _WIN32
#undef RECT
#undef byte
#undef u_long
#undef DrawText
/* WinSock's IPv4 member alias also collides with the PS1 kernel's TCB. */
#undef s_addr
#endif
static struct {
    SDL_Thread *thread;
    SDL_AtomicInt busy, done, progress, cancel;
    char root[4096], active[4096], verify_path[4096], version[32], archive_sha[65], message[180], result_message[180],
        result_path[4096], result_version[32], result_sha[65];
    int verify_only, success, result_activate;
} host_hd;

typedef struct {
    uint32_t h[8];
    uint64_t bytes;
    unsigned used;
    unsigned char block[64];
} HdSha;
static uint32_t HdRor(uint32_t x, unsigned n) { return (x >> n) | (x << (32 - n)); }
static void HdShaBlock(HdSha *s, const unsigned char *b) {
    static const uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    uint32_t w[64];
    for (unsigned i = 0; i < 16; ++i)
        w[i] = (uint32_t)b[i * 4] << 24 | (uint32_t)b[i * 4 + 1] << 16 | (uint32_t)b[i * 4 + 2] << 8 |
               b[i * 4 + 3];
    for (unsigned i = 16; i < 64; ++i) {
        uint32_t x = w[i - 15], y = w[i - 2];
        w[i] = w[i - 16] + (HdRor(x, 7) ^ HdRor(x, 18) ^ (x >> 3)) + w[i - 7] +
               (HdRor(y, 17) ^ HdRor(y, 19) ^ (y >> 10));
    }
    uint32_t a = s->h[0], c = s->h[2], b0 = s->h[1], d = s->h[3], e = s->h[4], f = s->h[5], g = s->h[6],
             h = s->h[7];
    for (unsigned i = 0; i < 64; ++i) {
        uint32_t t = h + (HdRor(e, 6) ^ HdRor(e, 11) ^ HdRor(e, 25)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
        uint32_t u = (HdRor(a, 2) ^ HdRor(a, 13) ^ HdRor(a, 22)) + ((a & b0) ^ (a & c) ^ (b0 & c));
        h = g;
        g = f;
        f = e;
        e = d + t;
        d = c;
        c = b0;
        b0 = a;
        a = t + u;
    }
    s->h[0] += a;
    s->h[1] += b0;
    s->h[2] += c;
    s->h[3] += d;
    s->h[4] += e;
    s->h[5] += f;
    s->h[6] += g;
    s->h[7] += h;
}
static void HdShaInit(HdSha *s) {
    *s = (HdSha){
        {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19},
        0,
        0,
        {0}};
}
static void HdShaAdd(HdSha *s, const void *ptr, size_t n) {
    const unsigned char *p = ptr;
    s->bytes += n;
    while (n) {
        size_t k = 64 - s->used;
        if (k > n)
            k = n;
        memcpy(s->block + s->used, p, k);
        s->used += (unsigned)k;
        p += k;
        n -= k;
        if (s->used == 64) {
            HdShaBlock(s, s->block);
            s->used = 0;
        }
    }
}
static void HdShaEnd(HdSha *s, char out[65]) {
    uint64_t bits = s->bytes * 8;
    unsigned char pad[128] = {0x80};
    size_t n = s->used < 56 ? 56 - s->used : 120 - s->used;
    HdShaAdd(s, pad, n);
    for (unsigned i = 0; i < 8; ++i)
        pad[i] = (unsigned char)(bits >> (56 - i * 8));
    HdShaAdd(s, pad, 8);
    for (unsigned i = 0; i < 8; ++i)
        snprintf(out + i * 8, 9, "%08x", s->h[i]);
}
static int HdHashFile(const char *path, char out[65]) {
    SDL_IOStream *f = SDL_IOFromFile(path, "rb");
    if (!f)
        return 0;
    unsigned char block[65536];
    HdSha s;
    HdShaInit(&s);
    size_t n;
    while ((n = SDL_ReadIO(f, block, sizeof(block)))) {
        if (SDL_GetAtomicInt(&host_hd.cancel)) {
            SDL_CloseIO(f);
            return 0;
        }
        HdShaAdd(&s, block, n);
    }
    int ok = SDL_GetIOStatus(f) == SDL_IO_STATUS_EOF;
    SDL_CloseIO(f);
    HdShaEnd(&s, out);
    return ok;
}
static int HdPath(char *out, size_t n, const char *a, const char *b) {
    int k = snprintf(out, n, "%s/%s", a, b);
    if (k < 0 || (size_t)k >= n) {
        if (n)
            out[0] = 0;
        return 0;
    }
    return 1;
}
static int HdHex(const char *s) {
    if (!s || strlen(s) != 64)
        return 0;
    for (unsigned i = 0; i < 64; ++i)
        if (!strchr("0123456789abcdef", s[i]))
            return 0;
    return 1;
}
static int HdName(const char *s) {
    if (!s)
        return 0;
    if (!strcmp(s, "manifest.json"))
        return 1;
    size_t n = strlen(s);
    if (n < 21 || n > 100 || strspn(s, "0123456789abcdef") != 16)
        return 0;
    const char *suffix = s + 16;
    while (*suffix == '-') {
        suffix++;
        if (*suffix == '-')
            suffix++;
        size_t digits = strspn(suffix, "0123456789");
        if (!digits)
            return 0;
        suffix += digits;
    }
    if (!strncmp(suffix, ".movie.", 7))
        suffix += 6;
    else if (!strncmp(suffix, ".fg.", 4))
        suffix += 3;
    return !strcmp(suffix, ".webp") || !strcmp(suffix, ".ref.png") || !strcmp(suffix, ".pe2fg") ||
           !strcmp(suffix, ".pe2bg");
}
static const char *HdString(const cJSON *j, const char *key) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(j, key);
    return cJSON_IsString(v) ? v->valuestring : NULL;
}
static cJSON *HdJsonFile(const char *path, size_t limit) {
    size_t n = 0;
    char *data = SDL_LoadFile(path, &n);
    if (!data)
        return NULL;
    cJSON *j = n <= limit ? cJSON_ParseWithLength(data, n) : NULL;
    SDL_free(data);
    return j;
}
static int HdSavePointer(const char *directory, const char *version, const char *sha) {
    cJSON *j = cJSON_CreateObject();
    if (!j)
        return 0;
    cJSON_AddStringToObject(j, "directory", directory);
    cJSON_AddStringToObject(j, "version", version);
    cJSON_AddStringToObject(j, "sha256", sha);
    char *text = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    if (!text)
        return 0;
    char path[4096] = {0}, tmp[4096] = {0}, name[96];
    snprintf(name, sizeof(name), "active.new-%016llx-%08x.json",
             (unsigned long long)SDL_GetPerformanceCounter(), (unsigned)SDL_rand(0x7fffffff));
    int ok = HdPath(path, sizeof(path), host_hd.root, "active.json") &&
             HdPath(tmp, sizeof(tmp), host_hd.root, name) && SDL_SaveFile(tmp, text, strlen(text)) &&
             SDL_RenamePath(tmp, path);
    if (!ok && *tmp)
        SDL_RemovePath(tmp);
    cJSON_free(text);
    return ok;
}
static int HdAllow(cJSON *files, const char *name, const char *sha) {
    if (!HdName(name) || !HdHex(sha) || !strcmp(name, "manifest.json"))
        return 0;
    const cJSON *old = cJSON_GetObjectItemCaseSensitive(files, name);
    if (old)
        return cJSON_IsString(old) && !strcmp(old->valuestring, sha);
    return cJSON_AddStringToObject(files, name, sha) != NULL;
}
static cJSON *HdFiles(const cJSON *manifest) {
    cJSON *files = cJSON_CreateObject();
    const cJSON *atlases = cJSON_GetObjectItemCaseSensitive(manifest, "atlases"),
                *extras = cJSON_GetObjectItemCaseSensitive(manifest, "extras"), *r;
    if (!files || !cJSON_IsArray(atlases) || cJSON_GetArraySize(atlases) < 1 ||
        cJSON_GetArraySize(atlases) > 8192)
        goto fail;
    cJSON_ArrayForEach(r, atlases) if (!HdAllow(files, HdString(r, "file"), HdString(r, "atlas_sha256")) ||
                                       !HdAllow(files, HdString(r, "reference_file"),
                                                HdString(r, "reference_sha256"))) goto fail;
    if (extras && !cJSON_IsArray(extras))
        goto fail;
    cJSON_ArrayForEach(r, extras) if (!HdAllow(files, HdString(r, "file"), HdString(r, "sha256"))) goto fail;
    if (cJSON_GetArraySize(files) > 16384)
        goto fail;
    return files;
fail:
    cJSON_Delete(files);
    return NULL;
}
static int HdVerify(const char *directory) {
    char path[4096], actual[65];
    if (!HdPath(path, sizeof(path), directory, "manifest.json"))
        return 0;
    cJSON *manifest = HdJsonFile(path, 8 * 1024 * 1024);
    if (!manifest)
        return 0;
    cJSON *files = HdFiles(manifest);
    cJSON_Delete(manifest);
    if (!files)
        return 0;
    const cJSON *r;
    int ok = 1, n = 0, total = cJSON_GetArraySize(files);
    cJSON_ArrayForEach(r, files) {
        if (SDL_GetAtomicInt(&host_hd.cancel) || !HdPath(path, sizeof(path), directory, r->string) ||
            !HdHashFile(path, actual) || strcmp(actual, r->valuestring)) {
            ok = 0;
            break;
        }
        SDL_SetAtomicInt(&host_hd.progress, 97 + (++n * 2 / total));
    }
    cJSON_Delete(files);
    return ok;
}
static size_t HdZipRead(void *opaque, mz_uint64 at, void *buffer, size_t n) {
    SDL_IOStream *f = opaque;
    return SDL_SeekIO(f, (Sint64)at, SDL_IO_SEEK_SET) < 0 ? 0 : SDL_ReadIO(f, buffer, n);
}
static SDL_EnumerationResult HdRemoveEntry(void *unused, const char *directory, const char *name) {
    (void)unused;
    char p[4096];
    if (HdPath(p, sizeof(p), directory, name))
        SDL_RemovePath(p);
    return SDL_ENUM_CONTINUE;
}
static void HdClean(const char *directory) {
    if (!*directory)
        return;
    SDL_EnumerateDirectory(directory, HdRemoveEntry, NULL);
    SDL_RemovePath(directory);
}
static int HdUnpack(const char *archive, const char *directory, const char *version) {
    SDL_IOStream *io = SDL_IOFromFile(archive, "rb");
    if (!io)
        return 0;
    Sint64 size = SDL_GetIOSize(io);
    mz_zip_archive zip = {0};
    zip.m_pRead = HdZipRead;
    zip.m_pIO_opaque = io;
    int started = 0, ok = 0;
    void *bytes = NULL;
    cJSON *manifest = NULL, *files = NULL, *seen = NULL;
    if (size < 0 || !mz_zip_reader_init(&zip, (mz_uint64)size, 0))
        goto end;
    started = 1;
    int count = (int)mz_zip_reader_get_num_files(&zip),
        index = mz_zip_reader_locate_file(&zip, "manifest.json", NULL, MZ_ZIP_FLAG_CASE_SENSITIVE);
    mz_zip_archive_file_stat stat;
    if (count < 2 || count > 16385 || index < 0 || !mz_zip_reader_file_stat(&zip, (mz_uint)index, &stat) ||
        stat.m_uncomp_size > 8 * 1024 * 1024)
        goto end;
    size_t length = 0;
    bytes = mz_zip_reader_extract_to_heap(&zip, (mz_uint)index, &length, 0);
    if (!bytes)
        goto end;
    manifest = cJSON_ParseWithLength(bytes, length);
    mz_free(bytes);
    bytes = NULL;
    if (!manifest || !HdString(manifest, "version") || strcmp(HdString(manifest, "version"), version) ||
        !(files = HdFiles(manifest)) || count != cJSON_GetArraySize(files) + 1)
        goto end;
    seen = cJSON_CreateObject();
    if (!seen)
        goto end;
    mz_uint64 total = 0;
    for (int i = 0; i < count; ++i) {
        if (SDL_GetAtomicInt(&host_hd.cancel) || !mz_zip_reader_file_stat(&zip, (mz_uint)i, &stat) ||
            !HdName(stat.m_filename) || mz_zip_reader_is_file_a_directory(&zip, (mz_uint)i) ||
            mz_zip_reader_is_file_encrypted(&zip, (mz_uint)i) ||
            !mz_zip_reader_is_file_supported(&zip, (mz_uint)i) ||
            ((stat.m_external_attr >> 16) & 0170000) == 0120000 || stat.m_uncomp_size > 64 * 1024 * 1024 ||
            cJSON_GetObjectItemCaseSensitive(seen, stat.m_filename))
            goto end;
        if (strcmp(stat.m_filename, "manifest.json") &&
            !cJSON_GetObjectItemCaseSensitive(files, stat.m_filename))
            goto end;
        total += stat.m_uncomp_size;
        if (total > UINT64_C(2147483648))
            goto end;
        if (!cJSON_AddBoolToObject(seen, stat.m_filename, 1))
            goto end;
        bytes = mz_zip_reader_extract_to_heap(&zip, (mz_uint)i, &length, 0);
        char path[4096];
        if (!bytes || !HdPath(path, sizeof(path), directory, stat.m_filename) ||
            !SDL_SaveFile(path, bytes, length))
            goto end;
        mz_free(bytes);
        bytes = NULL;
        SDL_SetAtomicInt(&host_hd.progress, 96 + (i * 2 / count));
    }
    ok = HdVerify(directory);
end:
    if (bytes)
        mz_free(bytes);
    cJSON_Delete(seen);
    cJSON_Delete(files);
    cJSON_Delete(manifest);
    if (started)
        mz_zip_reader_end(&zip);
    SDL_CloseIO(io);
    return ok;
}
typedef struct {
    SDL_IOStream *file;
    char data[16385];
    size_t used;
    uint64_t expected, written;
    HdSha sha;
} HdTransfer;
static size_t HdWrite(char *p, size_t a, size_t b, void *opaque) {
    HdTransfer *t = opaque;
    if (a && b > SIZE_MAX / a)
        return 0;
    size_t n = a * b;
    if (SDL_GetAtomicInt(&host_hd.cancel))
        return 0;
    if (t->file) {
        if (t->written > t->expected || n > t->expected - t->written)
            return 0;
        size_t k = SDL_WriteIO(t->file, p, n);
        HdShaAdd(&t->sha, p, k);
        t->written += k;
        return k;
    }
    if (n > sizeof(t->data) - 1 - t->used)
        return 0;
    memcpy(t->data + t->used, p, n);
    t->used += n;
    t->data[t->used] = 0;
    return n;
}
static int HdProgress(void *opaque, curl_off_t total, curl_off_t now, curl_off_t upload_total,
                      curl_off_t uploaded) {
    (void)total;
    (void)upload_total;
    (void)uploaded;
    HdTransfer *t = opaque;
    if (t->file && t->expected)
        SDL_SetAtomicInt(&host_hd.progress, (int)((uint64_t)now * 95 / t->expected));
    return SDL_GetAtomicInt(&host_hd.cancel);
}
static int HdRequest(const char *url, HdTransfer *transfer, const char *download_id) {
    CURL *curl = curl_easy_init();
    if (!curl)
        return 0;
    char ua[160], version[100], platform[100], id[128], build[100];
    snprintf(ua, sizeof(ua), "ParasiteEveII/%s (%s; WebP; build %s)", PE2_VERSION, SDL_GetPlatform(),
             "hd.1401.3");
    snprintf(version, sizeof(version), "X-PE-Version: %s", "0.3.9");
    snprintf(platform, sizeof(platform), "X-PE-Platform: %s", SDL_GetPlatform());
    snprintf(id, sizeof(id), "X-PE-Download-ID: %s", download_id);
    snprintf(build, sizeof(build), "X-PE-Build: %s", "hd.1401.3");
    struct curl_slist *headers = NULL;
    headers = curl_slist_append(headers, version);
    headers = curl_slist_append(headers, platform);
    headers = curl_slist_append(headers, id);
    headers = curl_slist_append(headers, build);
    headers = curl_slist_append(headers, "X-PE-HD-Features: pe2-atlas-v1");
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, ua);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "https,http");
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 7200L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1024L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 60L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, HdWrite);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, transfer);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, HdProgress);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, transfer);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
    CURLcode result = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    return result == CURLE_OK && status == 200;
}
static int HdWorker(void *unused) {
    (void)unused;
    char archive[4096] = {0}, staging[4096] = {0}, final[4096], actual[65], url[512], id[80];
    cJSON *catalog = NULL;
    host_hd.success = 0;
    host_hd.result_activate = 0;
    SDL_strlcpy(host_hd.result_message, "Download failed. Your previous pack is unchanged.",
                sizeof(host_hd.result_message));
    if (host_hd.verify_only) {
        host_hd.success = *host_hd.verify_path && HdVerify(host_hd.verify_path);
        SDL_strlcpy(host_hd.result_message,
                    host_hd.success ? "Installed pack verified."
                                    : "Verification failed. Download a fresh copy.",
                    sizeof(host_hd.result_message));
        goto end;
    }
    const char *base = SDL_getenv("PE2_HD_SERVER");
    if (!base || !*base)
        base = "https://pe.polanka.ovh";
    unsigned local_port = 0;
    char trailing;
    int local = sscanf(base, "http://127.0.0.1:%u%c", &local_port, &trailing) == 1 && local_port > 0 &&
                local_port <= 65535;
    if (strcmp(base, "https://pe.polanka.ovh") && !local) {
        SDL_strlcpy(host_hd.result_message, "Invalid mod server override.", sizeof(host_hd.result_message));
        goto end;
    }
    snprintf(id, sizeof(id), "pe-%016llx-%08x", (unsigned long long)SDL_GetPerformanceCounter(),
             (unsigned)SDL_rand(0x7fffffff));
    snprintf(url, sizeof(url), "%s/pe2/api/mods/upscale/latest", base);
    HdTransfer transfer = {0};
    if (!HdRequest(url, &transfer, id) || !(catalog = cJSON_ParseWithLength(transfer.data, transfer.used))) {
        SDL_strlcpy(host_hd.result_message, "Could not fetch the mod catalog. Previous pack kept.",
                    sizeof(host_hd.result_message));
        goto end;
    }
    const char *format = HdString(catalog, "format");
    if (!format || strcmp(format, "webp-reference-png")) {
        SDL_strlcpy(host_hd.result_message, "This pack needs a newer game build.",
                    sizeof(host_hd.result_message));
        goto end;
    }
    const cJSON *features = cJSON_GetObjectItemCaseSensitive(catalog, "required_features");
    if (features && !cJSON_IsArray(features)) {
        SDL_strlcpy(host_hd.result_message, "Invalid background pack requirements. Previous pack kept.",
                    sizeof(host_hd.result_message));
        goto end;
    }
    const cJSON *feature = NULL;
    cJSON_ArrayForEach(feature, features) {
        if (!cJSON_IsString(feature) || strcmp(feature->valuestring, "pe2-atlas-v1")) {
            SDL_strlcpy(host_hd.result_message, "This pack needs a newer game build. Previous pack kept.",
                        sizeof(host_hd.result_message));
            goto end;
        }
    }
    const char *version = HdString(catalog, "version"), *sha = HdString(catalog, "sha256"),
               *remote = HdString(catalog, "url");
    const cJSON *size = cJSON_GetObjectItemCaseSensitive(catalog, "size");
    if (!version || strlen(version) > 20 || !strchr(version, '.') || !HdHex(sha) || !remote ||
        !cJSON_IsNumber(size) || size->valuedouble < 1 || size->valuedouble > 2147483648.0)
        goto end;
    for (const char *p = version; *p; ++p)
        if (!isdigit((unsigned char)*p) && *p != '.')
            goto end;
    snprintf(url, sizeof(url), "%s/pe2/upscale-v%s.zip", base, version);
    if (strcmp(remote, url))
        goto end;
    if (*host_hd.active && !strcmp(version, host_hd.version) && !strcmp(sha, host_hd.archive_sha) &&
        HdVerify(host_hd.active)) {
        /* Returning to a drive with a verified pack must also reselect it. */
        SDL_strlcpy(host_hd.result_path, host_hd.active, sizeof(host_hd.result_path));
        SDL_strlcpy(host_hd.result_version, version, sizeof(host_hd.result_version));
        SDL_strlcpy(host_hd.result_sha, sha, sizeof(host_hd.result_sha));
        host_hd.success = 1;
        host_hd.result_activate = 1;
        SDL_strlcpy(host_hd.result_message, "Background pack is up to date and verified.",
                    sizeof(host_hd.result_message));
        goto end;
    }
    char name[100], stage_name[100], archive_name[100];
    snprintf(stage_name, sizeof(stage_name), "install-%s.partial", id);
    snprintf(archive_name, sizeof(archive_name), "download-%s.partial.zip", id);
    snprintf(name, sizeof(name), "v%s-%.16s-%s", version, sha, id);
    if (!HdPath(final, sizeof(final), host_hd.root, name) ||
        !HdPath(staging, sizeof(staging), host_hd.root, stage_name) ||
        !HdPath(archive, sizeof(archive), host_hd.root, archive_name))
        goto end;
    HdClean(staging);
    if (!SDL_CreateDirectory(staging))
        goto end;
    memset(&transfer, 0, sizeof(transfer));
    transfer.expected = (uint64_t)size->valuedouble;
    HdShaInit(&transfer.sha);
    transfer.file = SDL_IOFromFile(archive, "wb");
    if (!transfer.file)
        goto end;
    int fetched = HdRequest(url, &transfer, id);
    int closed = SDL_CloseIO(transfer.file);
    transfer.file = NULL;
    HdShaEnd(&transfer.sha, actual);
    if (!fetched || !closed || transfer.written != transfer.expected) {
        SDL_strlcpy(host_hd.result_message, "Download interrupted. Previous pack kept.",
                    sizeof(host_hd.result_message));
        goto end;
    }
    if (strcmp(actual, sha)) {
        SDL_strlcpy(host_hd.result_message, "Download checksum mismatch. Previous pack kept.",
                    sizeof(host_hd.result_message));
        goto end;
    }
    SDL_SetAtomicInt(&host_hd.progress, 96);
    if (!HdUnpack(archive, staging, version)) {
        SDL_strlcpy(host_hd.result_message, "Pack validation failed. Previous pack kept.",
                    sizeof(host_hd.result_message));
        goto end;
    }
    if (!SDL_CompareAndSwapAtomicInt(&host_hd.cancel, 0, 2) || !SDL_RenamePath(staging, final))
        goto end;
    staging[0] = 0;
    if (!HdSavePointer(final, version, sha)) {
        HdClean(final);
        goto end;
    }
    SDL_strlcpy(host_hd.result_path, final, sizeof(host_hd.result_path));
    SDL_strlcpy(host_hd.result_version, version, sizeof(host_hd.result_version));
    SDL_strlcpy(host_hd.result_sha, sha, sizeof(host_hd.result_sha));
    host_hd.success = 1;
    host_hd.result_activate = 1;
    SDL_strlcpy(host_hd.result_message, "Installed. Choose 2x or higher in Graphics.",
                sizeof(host_hd.result_message));
end:
    cJSON_Delete(catalog);
    if (*archive)
        SDL_RemovePath(archive);
    HdClean(staging);
    if (SDL_GetAtomicInt(&host_hd.cancel) == 1) {
        host_hd.success = 0;
        SDL_strlcpy(host_hd.result_message, "Cancelled. Your previous pack is unchanged.",
                    sizeof(host_hd.result_message));
    }
    if (host_hd.success)
        SDL_SetAtomicInt(&host_hd.progress, 100);
    SDL_SetAtomicInt(&host_hd.done, 1);
    return 0;
}
