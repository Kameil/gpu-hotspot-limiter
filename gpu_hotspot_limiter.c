#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <winhttp.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

/* ---------------- Versao e auto-update ---------------- */
#define APP_VERSION              "v1.0.7"
#define LOG_FILE_NAME            "hotspot.log"
#define LOG_MAX_BYTES            (2L * 1024L * 1024L)
#define LOG_OK_INTERVAL_MS       (30UL * 1000UL) /* Loga [OK] no arquivo a cada 30s */
#define GITHUB_API_HOST          L"api.github.com"
#define GITHUB_LATEST_PATH       L"/repos/desenrolado-s/gpu-hotspot-limiter/releases/latest"
#define RELEASE_ASSET_NAME       "gpu_hotspot_limiter.exe"
#define UPDATE_CHECK_INTERVAL_MS (6UL * 60UL * 60UL * 1000UL) /* A cada 6 horas */

/* ---------------- Configuracoes do controlador ---------------- */
#define HOTSPOT_LIMIT_C          105.0   /* Comeca a limitar a partir de 105 C */
#define HOTSPOT_CRITICAL_C       110.0   /* Corte agressivo a partir de 110 C  */
#define HOTSPOT_RECOVER_C        100.0   /* Volta a subir abaixo de 100 C      */
#define CLOCK_STEP_DOWN_MHZ      50      /* Reducao por ciclo (>= 105 C)       */
#define CLOCK_STEP_CRITICAL_MHZ  150     /* Reducao por ciclo (>= 110 C)       */
#define CLOCK_STEP_UP_MHZ        25      /* Recuperacao por ciclo (< 100 C)    */
#define POLL_INTERVAL_MS         500     /* Intervalo de leitura (500 ms)      */

/* ---------------- Definicoes basicas do AMD ADL ---------------- */
#define ADL_OK                        0
#define ADL_MAX_PATH                  256
#define ADL_PMLOG_MAX_SENSORS         256
#define ADL_PMLOG_CLK_GFXCLK          1
#define ADL_PMLOG_TEMPERATURE_EDGE    8
#define ADL_PMLOG_TEMPERATURE_HOTSPOT 27
#define OD8_GFXCLK_FMAX               0

typedef void* ADL_CONTEXT_HANDLE;
typedef void* (__stdcall *ADL_MAIN_MALLOC_CALLBACK)(int);

typedef struct AdapterInfo {
    int  iSize;
    int  iAdapterIndex;
    char strUDID[ADL_MAX_PATH];
    int  iBusNumber;
    int  iDeviceNumber;
    int  iFunctionNumber;
    int  iVendorID;
    char strAdapterName[ADL_MAX_PATH];
    char strDisplayName[ADL_MAX_PATH];
    int  iPresent;
#if defined(_WIN32) || defined(_WIN64)
    int  iExist;
    char strDriverPath[ADL_MAX_PATH];
    char strDriverPathExt[ADL_MAX_PATH];
    char strPNPString[ADL_MAX_PATH];
    int  iOSDisplayIndex;
#endif
} AdapterInfo;

typedef struct ADLSingleSensorData {
    int supported;
    int value;
} ADLSingleSensorData;

typedef struct ADLPMLogDataOutput {
    int size;
    ADLSingleSensorData sensors[ADL_PMLOG_MAX_SENSORS];
} ADLPMLogDataOutput;

typedef struct ADLOD8SingleInitSetting {
    int featureID;
    int minValue;
    int maxValue;
    int defaultValue;
} ADLOD8SingleInitSetting;

typedef struct ADLOD8SingleSetSetting {
    int value;
    int requested;
    int reset;
} ADLOD8SingleSetSetting;

/* Buffers flexiveis para acomodar o count exato retornado pelo driver */
typedef struct ADLOD8InitSettingDyn {
    int count;
    int overdrive8Capabilities;
    ADLOD8SingleInitSetting od8SettingTable[64];
} ADLOD8InitSettingDyn;

typedef struct ADLOD8SetSettingDyn {
    int count;
    ADLOD8SingleSetSetting od8SettingTable[1];
} ADLOD8SetSettingDyn;

typedef struct ADLOD8CurrentSettingDyn {
    int count;
    int Od8SettingTable[1];
} ADLOD8CurrentSettingDyn;

/* ---------------- Ponteiros de funcao da atiadlxx.dll ---------------- */
typedef int (*PFN_ADL2_Main_Control_Create)(ADL_MAIN_MALLOC_CALLBACK, int, ADL_CONTEXT_HANDLE*);
typedef int (*PFN_ADL2_Main_Control_Destroy)(ADL_CONTEXT_HANDLE);
typedef int (*PFN_ADL2_Adapter_NumberOfAdapters_Get)(ADL_CONTEXT_HANDLE, int*);
typedef int (*PFN_ADL2_Adapter_AdapterInfo_Get)(ADL_CONTEXT_HANDLE, AdapterInfo*, int);
typedef int (*PFN_ADL2_Overdrive_Caps)(ADL_CONTEXT_HANDLE, int, int*, int*, int*);
typedef int (*PFN_ADL2_New_QueryPMLogData_Get)(ADL_CONTEXT_HANDLE, int, ADLPMLogDataOutput*);
typedef int (*PFN_ADL2_Overdrive8_Init_Setting_Get)(ADL_CONTEXT_HANDLE, int, ADLOD8InitSettingDyn*);
typedef int (*PFN_ADL2_Overdrive8_Init_SettingX2_Get)(ADL_CONTEXT_HANDLE, int, int*, int*, ADLOD8SingleInitSetting**);
typedef int (*PFN_ADL2_Overdrive8_Current_Setting_Get)(ADL_CONTEXT_HANDLE, int, void*);
typedef int (*PFN_ADL2_Overdrive8_Current_SettingX2_Get)(ADL_CONTEXT_HANDLE, int, int*, int**);
typedef int (*PFN_ADL2_Overdrive8_Setting_Set)(ADL_CONTEXT_HANDLE, int, void*, void*);

static PFN_ADL2_Main_Control_Create              pADL2_Main_Control_Create = NULL;
static PFN_ADL2_Main_Control_Destroy             pADL2_Main_Control_Destroy = NULL;
static PFN_ADL2_Adapter_NumberOfAdapters_Get     pADL2_Adapter_NumberOfAdapters_Get = NULL;
static PFN_ADL2_Adapter_AdapterInfo_Get          pADL2_Adapter_AdapterInfo_Get = NULL;
static PFN_ADL2_Overdrive_Caps                   pADL2_Overdrive_Caps = NULL;
static PFN_ADL2_New_QueryPMLogData_Get           pADL2_New_QueryPMLogData_Get = NULL;
static PFN_ADL2_Overdrive8_Init_Setting_Get      pADL2_Overdrive8_Init_Setting_Get = NULL;
static PFN_ADL2_Overdrive8_Init_SettingX2_Get    pADL2_Overdrive8_Init_SettingX2_Get = NULL;
static PFN_ADL2_Overdrive8_Current_Setting_Get   pADL2_Overdrive8_Current_Setting_Get = NULL;
static PFN_ADL2_Overdrive8_Current_SettingX2_Get pADL2_Overdrive8_Current_SettingX2_Get = NULL;
static PFN_ADL2_Overdrive8_Setting_Set           pADL2_Overdrive8_Setting_Set = NULL;

static volatile LONG g_running = 1;
static char g_logPath[MAX_PATH + 32] = {0};

static void InitLogPath(void) {
    char exePath[MAX_PATH] = {0};
    if (GetModuleFileNameA(NULL, exePath, MAX_PATH) == 0) return;

    char* lastSlash = strrchr(exePath, '\\');
    if (lastSlash) {
        *(lastSlash + 1) = '\0';
        snprintf(g_logPath, sizeof(g_logPath), "%s%s", exePath, LOG_FILE_NAME);
    } else {
        snprintf(g_logPath, sizeof(g_logPath), "%s", LOG_FILE_NAME);
    }
}

static void WriteLogLine(const char* fmt, ...) {
    if (g_logPath[0] == '\0') return;

    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (GetFileAttributesExA(g_logPath, GetFileExInfoStandard, &fad)) {
        if (fad.nFileSizeHigh > 0 || fad.nFileSizeLow > (DWORD)LOG_MAX_BYTES) {
            char oldLog[MAX_PATH + 40];
            snprintf(oldLog, sizeof(oldLog), "%s.old", g_logPath);
            DeleteFileA(oldLog);
            MoveFileA(g_logPath, oldLog);
        }
    }

    FILE* f = fopen(g_logPath, "a");
    if (!f) return;

    SYSTEMTIME st;
    GetLocalTime(&st);
    fprintf(f, "[%04d-%02d-%02d %02d:%02d:%02d] ",
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);

    va_list args;
    va_start(args, fmt);
    vfprintf(f, fmt, args);
    va_end(args);

    fputc('\n', f);
    fclose(f);
}

/* ===================================================================== */
/*                          Auto-update (GitHub)                         */
/* ===================================================================== */

static void CleanupOldExecutable(void) {
    char exePath[MAX_PATH] = {0};
    char oldPath[MAX_PATH + 8] = {0};
    if (GetModuleFileNameA(NULL, exePath, MAX_PATH) > 0) {
        snprintf(oldPath, sizeof(oldPath), "%s.old", exePath);
        DeleteFileA(oldPath);
    }
}

static int ParseSemver(const char* tag, int* major, int* minor, int* patch) {
    if (!tag) return 0;
    if (*tag == 'v' || *tag == 'V') tag++;
    *major = *minor = *patch = 0;
    int parsed = sscanf(tag, "%d.%d.%d", major, minor, patch);
    return (parsed >= 2);
}

static int IsNewerVersion(const char* remoteTag, const char* localTag) {
    int rMaj, rMin, rPat;
    int lMaj, lMin, lPat;
    if (!ParseSemver(remoteTag, &rMaj, &rMin, &rPat)) return 0;
    if (!ParseSemver(localTag,  &lMaj, &lMin, &lPat)) return 0;

    if (rMaj != lMaj) return (rMaj > lMaj);
    if (rMin != lMin) return (rMin > lMin);
    return (rPat > lPat);
}

static int ExtractJsonString(const char* json, const char* key, char* out, size_t outSize) {
    char pattern[128];
    snprintf(pattern, sizeof(pattern), "\"%s\"", key);

    const char* p = strstr(json, pattern);
    if (!p) return 0;
    p += strlen(pattern);

    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != ':') return 0;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != '"') return 0;
    p++;

    size_t i = 0;
    while (*p && *p != '"' && i + 1 < outSize) {
        if (*p == '\\' && *(p + 1)) {
            p++;
        }
        out[i++] = *p++;
    }
    out[i] = '\0';
    return (i > 0);
}

static int ExtractAssetDownloadUrl(const char* json, const char* assetName, char* out, size_t outSize) {
    const char* cursor = json;
    const char* key = "\"browser_download_url\"";
    size_t nameLen = strlen(assetName);

    while ((cursor = strstr(cursor, key)) != NULL) {
        char candidate[1024] = {0};
        if (ExtractJsonString(cursor, "browser_download_url", candidate, sizeof(candidate))) {
            size_t len = strlen(candidate);
            if (len >= nameLen && strcmp(candidate + len - nameLen, assetName) == 0) {
                snprintf(out, outSize, "%s", candidate);
                return 1;
            }
        }
        cursor += strlen(key);
    }
    return 0;
}

static char* HttpGetToMemory(const wchar_t* host, const wchar_t* path, DWORD* outLen) {
    *outLen = 0;
    HINTERNET hSession = WinHttpOpen(L"gpu-hotspot-limiter/" L"1.0",
                                     WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                     WINHTTP_NO_PROXY_NAME,
                                     WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return NULL;

    WinHttpSetTimeouts(hSession, 5000, 5000, 10000, 15000);

    HINTERNET hConnect = WinHttpConnect(hSession, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        return NULL;
    }

    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", path, NULL,
                                            WINHTTP_NO_REFERER,
                                            WINHTTP_DEFAULT_ACCEPT_TYPES,
                                            WINHTTP_FLAG_SECURE);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return NULL;
    }

    const wchar_t* headers = L"Accept: application/vnd.github+json\r\n";
    BOOL ok = WinHttpSendRequest(hRequest, headers, (DWORD)-1L,
                                 WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
              WinHttpReceiveResponse(hRequest, NULL);

    if (!ok) {
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return NULL;
    }

    DWORD statusCode = 0;
    DWORD statusSize = sizeof(statusCode);
    WinHttpQueryHeaders(hRequest,
                        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX,
                        &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX);

    if (statusCode != 200) {
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return NULL;
    }

    char* buffer = NULL;
    DWORD total = 0;
    for (;;) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(hRequest, &avail) || avail == 0) break;

        char* grown = (char*)realloc(buffer, (size_t)total + avail + 1);
        if (!grown) {
            free(buffer);
            buffer = NULL;
            total = 0;
            break;
        }
        buffer = grown;

        DWORD readBytes = 0;
        if (!WinHttpReadData(hRequest, buffer + total, avail, &readBytes)) {
            free(buffer);
            buffer = NULL;
            total = 0;
            break;
        }
        total += readBytes;
        buffer[total] = '\0';

        if (total > 2 * 1024 * 1024) { /* Limite de seguranca de 2 MB para JSON */
            free(buffer);
            buffer = NULL;
            total = 0;
            break;
        }
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);

    *outLen = total;
    return buffer;
}

static int DownloadUrlToFile(const char* urlUtf8, const char* destPath) {
    wchar_t urlW[1024];
    if (MultiByteToWideChar(CP_UTF8, 0, urlUtf8, -1, urlW, 1024) == 0) return 0;

    URL_COMPONENTS uc;
    memset(&uc, 0, sizeof(uc));
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {0};
    wchar_t path[1024] = {0};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 1024;

    if (!WinHttpCrackUrl(urlW, 0, 0, &uc)) return 0;

    HINTERNET hSession = WinHttpOpen(L"gpu-hotspot-limiter/1.0",
                                     WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                     WINHTTP_NO_PROXY_NAME,
                                     WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return 0;

    WinHttpSetTimeouts(hSession, 5000, 10000, 15000, 30000);

    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(hSession, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

    HINTERNET hConnect = WinHttpConnect(hSession, host, uc.nPort, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        return 0;
    }

    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", path, NULL,
                                            WINHTTP_NO_REFERER,
                                            WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return 0;
    }

    BOOL ok = WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                 WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
              WinHttpReceiveResponse(hRequest, NULL);

    DWORD statusCode = 0;
    DWORD statusSize = sizeof(statusCode);
    if (ok) {
        WinHttpQueryHeaders(hRequest,
                            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX,
                            &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX);
    }

    if (!ok || statusCode != 200) {
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return 0;
    }

    HANDLE hFile = CreateFileA(destPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) {
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return 0;
    }

    BYTE buf[8192];
    DWORD totalBytes = 0;
    BYTE magic[2] = {0, 0};
    int success = 1;

    for (;;) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(hRequest, &avail) || avail == 0) break;
        if (avail > sizeof(buf)) avail = sizeof(buf);

        DWORD readBytes = 0;
        if (!WinHttpReadData(hRequest, buf, avail, &readBytes) || readBytes == 0) break;

        if (totalBytes == 0 && readBytes >= 2) {
            magic[0] = buf[0];
            magic[1] = buf[1];
        }

        DWORD written = 0;
        if (!WriteFile(hFile, buf, readBytes, &written, NULL) || written != readBytes) {
            success = 0;
            break;
        }
        totalBytes += written;
    }

    CloseHandle(hFile);
    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);

    /* Garante que o arquivo baixado e realmente um executavel PE ("MZ") */
    if (!success || totalBytes < 4096 || magic[0] != 'M' || magic[1] != 'Z') {
        DeleteFileA(destPath);
        return 0;
    }

    return 1;
}

/* Retorna 1 se atualizou e lancou a nova versao (o processo atual deve encerrar). */
static int CheckForUpdateAndApply(void) {
    DWORD jsonLen = 0;
    char* json = HttpGetToMemory(GITHUB_API_HOST, GITHUB_LATEST_PATH, &jsonLen);
    if (!json || jsonLen == 0) {
        free(json);
        return 0;
    }

    char remoteTag[64] = {0};
    char downloadUrl[1024] = {0};
    int hasTag = ExtractJsonString(json, "tag_name", remoteTag, sizeof(remoteTag));
    int hasUrl = ExtractAssetDownloadUrl(json, RELEASE_ASSET_NAME, downloadUrl, sizeof(downloadUrl));
    free(json);

    if (!hasTag || !hasUrl) return 0;

    if (!IsNewerVersion(remoteTag, APP_VERSION)) {
        return 0;
    }

    printf("[UPDATE] Nova versao disponivel: %s (atual: %s). Baixando...\n", remoteTag, APP_VERSION);
    WriteLogLine("[UPDATE] Nova versao disponivel: %s (atual: %s). Baixando...", remoteTag, APP_VERSION);

    char exePath[MAX_PATH] = {0};
    char newPath[MAX_PATH + 8] = {0};
    char oldPath[MAX_PATH + 8] = {0};
    if (GetModuleFileNameA(NULL, exePath, MAX_PATH) == 0) return 0;

    snprintf(newPath, sizeof(newPath), "%s.new", exePath);
    snprintf(oldPath, sizeof(oldPath), "%s.old", exePath);

    if (!DownloadUrlToFile(downloadUrl, newPath)) {
        printf("[UPDATE] Falha ao baixar %s. Continuando na versao atual.\n", remoteTag);
        return 0;
    }

    DeleteFileA(oldPath);
    if (!MoveFileA(exePath, oldPath)) {
        printf("[UPDATE] Falha ao mover executavel atual.\n");
        DeleteFileA(newPath);
        return 0;
    }

    if (!MoveFileA(newPath, exePath)) {
        /* Reverte se nao conseguir substituir */
        MoveFileA(oldPath, exePath);
        DeleteFileA(newPath);
        printf("[UPDATE] Falha ao instalar nova versao.\n");
        return 0;
    }

    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);

    if (CreateProcessA(exePath, NULL, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        printf("[UPDATE] Atualizado para %s! Reiniciando...\n", remoteTag);
        WriteLogLine("[UPDATE] Atualizado para %s! Reiniciando...", remoteTag);
        return 1;
    }

    printf("[UPDATE] Nova versao instalada, mas falhou ao reiniciar automaticamente.\n");
    return 0;
}

/* ===================================================================== */
/*                        AMD ADL / Overdrive 8                          */
/* ===================================================================== */

static void* __stdcall ADL_Main_Memory_Alloc(int iSize) {
    return malloc((size_t)iSize);
}

static BOOL WINAPI ConsoleCtrlHandler(DWORD ctrlType) {
    (void)ctrlType;
    InterlockedExchange(&g_running, 0);
    return TRUE;
}

static double NormalizeTempC(int rawValue) {
    /* Em alguns drivers vem em graus inteiros (ex: 85), em outros em miligraus (85000) */
    return (rawValue > 1000) ? ((double)rawValue / 1000.0) : (double)rawValue;
}

static int LoadAdlFunctions(HMODULE hDll) {
    pADL2_Main_Control_Create = (PFN_ADL2_Main_Control_Create)
        GetProcAddress(hDll, "ADL2_Main_Control_Create");
    pADL2_Main_Control_Destroy = (PFN_ADL2_Main_Control_Destroy)
        GetProcAddress(hDll, "ADL2_Main_Control_Destroy");
    pADL2_Adapter_NumberOfAdapters_Get = (PFN_ADL2_Adapter_NumberOfAdapters_Get)
        GetProcAddress(hDll, "ADL2_Adapter_NumberOfAdapters_Get");
    pADL2_Adapter_AdapterInfo_Get = (PFN_ADL2_Adapter_AdapterInfo_Get)
        GetProcAddress(hDll, "ADL2_Adapter_AdapterInfo_Get");
    pADL2_Overdrive_Caps = (PFN_ADL2_Overdrive_Caps)
        GetProcAddress(hDll, "ADL2_Overdrive_Caps");
    pADL2_New_QueryPMLogData_Get = (PFN_ADL2_New_QueryPMLogData_Get)
        GetProcAddress(hDll, "ADL2_New_QueryPMLogData_Get");
    pADL2_Overdrive8_Init_Setting_Get = (PFN_ADL2_Overdrive8_Init_Setting_Get)
        GetProcAddress(hDll, "ADL2_Overdrive8_Init_Setting_Get");
    pADL2_Overdrive8_Init_SettingX2_Get = (PFN_ADL2_Overdrive8_Init_SettingX2_Get)
        GetProcAddress(hDll, "ADL2_Overdrive8_Init_SettingX2_Get");
    pADL2_Overdrive8_Current_Setting_Get = (PFN_ADL2_Overdrive8_Current_Setting_Get)
        GetProcAddress(hDll, "ADL2_Overdrive8_Current_Setting_Get");
    pADL2_Overdrive8_Current_SettingX2_Get = (PFN_ADL2_Overdrive8_Current_SettingX2_Get)
        GetProcAddress(hDll, "ADL2_Overdrive8_Current_SettingX2_Get");
    pADL2_Overdrive8_Setting_Set = (PFN_ADL2_Overdrive8_Setting_Set)
        GetProcAddress(hDll, "ADL2_Overdrive8_Setting_Set");

    return (pADL2_Main_Control_Create &&
            pADL2_Main_Control_Destroy &&
            pADL2_Adapter_NumberOfAdapters_Get &&
            pADL2_Adapter_AdapterInfo_Get &&
            pADL2_Overdrive_Caps &&
            pADL2_New_QueryPMLogData_Get &&
            (pADL2_Overdrive8_Init_SettingX2_Get || pADL2_Overdrive8_Init_Setting_Get) &&
            (pADL2_Overdrive8_Current_SettingX2_Get || pADL2_Overdrive8_Current_Setting_Get) &&
            pADL2_Overdrive8_Setting_Set);
}

static int QueryOd8Limits(ADL_CONTEXT_HANDLE ctx, int adapterIdx,
                          int* outNumFeatures, int* outMin, int* outMax, int* outDefault) {
    *outNumFeatures = 0;
    *outMin = -1;
    *outMax = -1;
    *outDefault = -1;

    if (pADL2_Overdrive8_Init_SettingX2_Get) {
        int od8Caps = 0, numInitFeatures = 0;
        ADLOD8SingleInitSetting* initList = NULL;
        int rc = pADL2_Overdrive8_Init_SettingX2_Get(ctx, adapterIdx, &od8Caps, &numInitFeatures, &initList);
        if (rc == ADL_OK && initList && numInitFeatures > 0) {
            *outNumFeatures = numInitFeatures;
            *outMin     = initList[OD8_GFXCLK_FMAX].minValue;
            *outMax     = initList[OD8_GFXCLK_FMAX].maxValue;
            *outDefault = initList[OD8_GFXCLK_FMAX].defaultValue;
            free(initList);
            return (*outMin > 0 && *outDefault > 0) ? ADL_OK : -2;
        }
        if (initList) free(initList);
    }

    if (pADL2_Overdrive8_Init_Setting_Get) {
        ADLOD8InitSettingDyn initDyn;
        memset(&initDyn, 0, sizeof(initDyn));
        initDyn.count = 64;
        int rc = pADL2_Overdrive8_Init_Setting_Get(ctx, adapterIdx, &initDyn);
        if (rc == ADL_OK && initDyn.count > 0) {
            *outNumFeatures = initDyn.count;
            *outMin     = initDyn.od8SettingTable[OD8_GFXCLK_FMAX].minValue;
            *outMax     = initDyn.od8SettingTable[OD8_GFXCLK_FMAX].maxValue;
            *outDefault = initDyn.od8SettingTable[OD8_GFXCLK_FMAX].defaultValue;
            return (*outMin > 0 && *outDefault > 0) ? ADL_OK : -2;
        }
        WriteLogLine("[DIAG] adapter %d: Init_Setting_Get rc=%d (count=%d)",
                     adapterIdx, rc, initDyn.count);
    }

    return -1;
}

static int FindOd8AdapterAndLimits(ADL_CONTEXT_HANDLE ctx, char* outName, size_t outNameSize,
                                   int* outNumFeatures, int* outMin, int* outMax, int* outDefault) {
    int numAdapters = 0;
    if (pADL2_Adapter_NumberOfAdapters_Get(ctx, &numAdapters) != ADL_OK || numAdapters <= 0) {
        printf("[DIAG] ADL2_Adapter_NumberOfAdapters_Get falhou ou retornou 0.\n");
        return -1;
    }

    size_t bufSize = (size_t)numAdapters * sizeof(AdapterInfo);
    AdapterInfo* adapters = (AdapterInfo*)calloc((size_t)numAdapters, sizeof(AdapterInfo));
    if (!adapters) return -1;

    if (pADL2_Adapter_AdapterInfo_Get(ctx, adapters, (int)bufSize) != ADL_OK) {
        printf("[DIAG] ADL2_Adapter_AdapterInfo_Get falhou.\n");
        free(adapters);
        return -1;
    }

    int chosen = -1;
    for (int i = 0; i < numAdapters; i++) {
        int isAmd = (adapters[i].iVendorID == 1002 || adapters[i].iVendorID == 0x1002);
        if (!isAmd || !adapters[i].iPresent) continue;

        int supported = 0, enabled = 0, odVersion = 0;
        int capsRc = pADL2_Overdrive_Caps(ctx, adapters[i].iAdapterIndex, &supported, &enabled, &odVersion);
        if (capsRc == ADL_OK && supported && odVersion == 8) {
            int qRc = QueryOd8Limits(ctx, adapters[i].iAdapterIndex, outNumFeatures, outMin, outMax, outDefault);
            if (qRc == ADL_OK) {
                chosen = adapters[i].iAdapterIndex;
                snprintf(outName, outNameSize, "%s", adapters[i].strAdapterName);
                break;
            }
        }
    }

    free(adapters);
    return chosen;
}

static int SetGfxMaxClock(ADL_CONTEXT_HANDLE ctx, int adapterIndex, int numFeatures, int targetMhz, int resetToDefault) {
    size_t allocFeatures = (numFeatures > 64) ? (size_t)numFeatures : 64;

    ADLOD8SetSettingDyn* setReq = (ADLOD8SetSettingDyn*)calloc(
        1, sizeof(int) + allocFeatures * sizeof(ADLOD8SingleSetSetting));
    ADLOD8CurrentSettingDyn* curOut = (ADLOD8CurrentSettingDyn*)calloc(
        1, sizeof(int) + allocFeatures * sizeof(int));

    if (!setReq || !curOut) {
        free(setReq);
        free(curOut);
        return -1;
    }

    setReq->count = numFeatures;
    curOut->count = numFeatures;
    setReq->od8SettingTable[OD8_GFXCLK_FMAX].value     = targetMhz;
    setReq->od8SettingTable[OD8_GFXCLK_FMAX].requested = 1;
    setReq->od8SettingTable[OD8_GFXCLK_FMAX].reset     = resetToDefault ? 1 : 0;

    int rc = pADL2_Overdrive8_Setting_Set(ctx, adapterIndex, setReq, curOut);

    free(setReq);
    free(curOut);
    return rc;
}

int main(void) {
    SetConsoleCtrlHandler(ConsoleCtrlHandler, TRUE);

    CleanupOldExecutable();
    InitLogPath();
    printf("GPU Hotspot Limiter %s\n", APP_VERSION);
    WriteLogLine("=== GPU Hotspot Limiter %s iniciado ===", APP_VERSION);

    if (CheckForUpdateAndApply()) {
        return 0;
    }

    HMODULE hDll = LoadLibraryA("atiadlxx.dll");
    if (!hDll) {
        printf("Erro: nao foi possivel carregar atiadlxx.dll (compile em 64-bit e verifique o driver AMD).\n");
        return 1;
    }

    if (!LoadAdlFunctions(hDll)) {
        printf("Erro: funcoes ADL2/Overdrive8 nao encontradas na DLL.\n");
        FreeLibrary(hDll);
        return 1;
    }

    ADL_CONTEXT_HANDLE ctx = NULL;
    if (pADL2_Main_Control_Create(ADL_Main_Memory_Alloc, 1, &ctx) != ADL_OK || !ctx) {
        printf("Erro: falha ao inicializar contexto ADL2.\n");
        FreeLibrary(hDll);
        return 1;
    }

    char gpuName[ADL_MAX_PATH] = {0};
    int numInitFeatures = 0, minClockMhz = -1, maxClockMhz = -1, defaultClockMhz = -1;
    int adapterIdx = FindOd8AdapterAndLimits(ctx, gpuName, sizeof(gpuName),
                                             &numInitFeatures, &minClockMhz, &maxClockMhz, &defaultClockMhz);
    if (adapterIdx < 0) {
        printf("Erro: nenhuma GPU AMD Overdrive 8 retornou limites validos para OD8_GFXCLK_FMAX.\n");
        pADL2_Main_Control_Destroy(ctx);
        FreeLibrary(hDll);
        return 1;
    }

    int numCurFeatures = 0;
    int* curList = NULL;
    int currentCapMhz = defaultClockMhz;
    if (pADL2_Overdrive8_Current_SettingX2_Get &&
        pADL2_Overdrive8_Current_SettingX2_Get(ctx, adapterIdx, &numCurFeatures, &curList) == ADL_OK && curList) {
        if (numCurFeatures > OD8_GFXCLK_FMAX && curList[OD8_GFXCLK_FMAX] > 0) {
            currentCapMhz = curList[OD8_GFXCLK_FMAX];
        }
        free(curList);
    } else if (pADL2_Overdrive8_Current_Setting_Get) {
        ADLOD8CurrentSettingDyn* curDyn = (ADLOD8CurrentSettingDyn*)calloc(
            1, sizeof(int) + 64 * sizeof(int));
        if (curDyn) {
            curDyn->count = 64;
            if (pADL2_Overdrive8_Current_Setting_Get(ctx, adapterIdx, curDyn) == ADL_OK &&
                curDyn->count > OD8_GFXCLK_FMAX && curDyn->Od8SettingTable[OD8_GFXCLK_FMAX] > 0) {
                currentCapMhz = curDyn->Od8SettingTable[OD8_GFXCLK_FMAX];
            }
            free(curDyn);
        }
    }

    /* Sempre usa o padrao de fabrica como teto de recuperacao para nunca ficar preso
       em um valor reduzido caso o processo anterior tenha sido encerrado no meio do throttle. */
    int originalCapMhz = defaultClockMhz;
    int isThrottlingByScript = (currentCapMhz < originalCapMhz);
    ULONGLONG lastUpdateCheck = GetTickCount64();
    ULONGLONG lastOkLog = 0;

    printf("GPU detectada: %s (adapter %d)\n", gpuName, adapterIdx);
    printf("Faixa OD8_GFXCLK_FMAX: %d - %d MHz (original atual: %d MHz, padrao: %d MHz)\n",
           minClockMhz, maxClockMhz, originalCapMhz, defaultClockMhz);
    printf("Log: %s\n", g_logPath);
    printf("Monitorando Hotspot (>= %.1f C reduz, < %.1f C recupera). Pressione Ctrl+C para sair.\n\n",
           HOTSPOT_LIMIT_C, HOTSPOT_RECOVER_C);

    WriteLogLine("GPU: %s (adapter %d) | OD8_GFXCLK_FMAX: %d-%d MHz (atual=%d, padrao=%d)",
                 gpuName, adapterIdx, minClockMhz, maxClockMhz, currentCapMhz, defaultClockMhz);

    while (InterlockedCompareExchange(&g_running, 1, 1) == 1) {
        if (GetTickCount64() - lastUpdateCheck >= UPDATE_CHECK_INTERVAL_MS) {
            lastUpdateCheck = GetTickCount64();
            if (CheckForUpdateAndApply()) {
                break;
            }
        }

        ADLPMLogDataOutput pmLog;
        memset(&pmLog, 0, sizeof(pmLog));
        pmLog.size = sizeof(pmLog);

        if (pADL2_New_QueryPMLogData_Get(ctx, adapterIdx, &pmLog) == ADL_OK) {
            if (pmLog.sensors[ADL_PMLOG_TEMPERATURE_HOTSPOT].supported) {
                double hotspotC = NormalizeTempC(pmLog.sensors[ADL_PMLOG_TEMPERATURE_HOTSPOT].value);
                double edgeC = pmLog.sensors[ADL_PMLOG_TEMPERATURE_EDGE].supported
                    ? NormalizeTempC(pmLog.sensors[ADL_PMLOG_TEMPERATURE_EDGE].value)
                    : 0.0;
                int curGfxClk = pmLog.sensors[ADL_PMLOG_CLK_GFXCLK].supported
                    ? pmLog.sensors[ADL_PMLOG_CLK_GFXCLK].value
                    : 0;

                int desiredCapMhz = currentCapMhz;
                int isCritical = 0;

                if (hotspotC >= HOTSPOT_CRITICAL_C) {
                    isCritical = 1;
                    desiredCapMhz = currentCapMhz - CLOCK_STEP_CRITICAL_MHZ;
                    if (desiredCapMhz < minClockMhz) desiredCapMhz = minClockMhz;
                } else if (hotspotC >= HOTSPOT_LIMIT_C) {
                    desiredCapMhz = currentCapMhz - CLOCK_STEP_DOWN_MHZ;
                    if (desiredCapMhz < minClockMhz) desiredCapMhz = minClockMhz;
                } else if (hotspotC < HOTSPOT_RECOVER_C && currentCapMhz < originalCapMhz) {
                    desiredCapMhz = currentCapMhz + CLOCK_STEP_UP_MHZ;
                    if (desiredCapMhz > originalCapMhz) desiredCapMhz = originalCapMhz;
                }

                if (desiredCapMhz != currentCapMhz) {
                    int rc = SetGfxMaxClock(ctx, adapterIdx, numInitFeatures, desiredCapMhz, 0);
                    if (rc == ADL_OK) {
                        currentCapMhz = desiredCapMhz;
                        isThrottlingByScript = (currentCapMhz < originalCapMhz);
                        const char* tag = isCritical ? "CRITICO" : "AJUSTE";
                        printf("[%s] Hotspot: %.1f C | Edge: %.1f C | Clock real: %d MHz | Novo teto: %d MHz\n",
                               tag, hotspotC, edgeC, curGfxClk, currentCapMhz);
                        WriteLogLine("[%s] Hotspot: %.1f C | Edge: %.1f C | Clock real: %d MHz | Novo teto: %d MHz",
                                     tag, hotspotC, edgeC, curGfxClk, currentCapMhz);
                    } else {
                        printf("[ERRO ADL %d] Hotspot: %.1f C | Edge: %.1f C | Clock real: %d MHz | Falha ao ajustar teto para %d MHz\n",
                               rc, hotspotC, edgeC, curGfxClk, desiredCapMhz);
                        WriteLogLine("[ERRO ADL %d] Hotspot: %.1f C | Edge: %.1f C | Clock real: %d MHz | Falha ao ajustar teto para %d MHz",
                                     rc, hotspotC, edgeC, curGfxClk, desiredCapMhz);
                    }
                } else {
                    printf("[OK] Hotspot: %.1f C | Edge: %.1f C | Clock real: %d MHz | Teto: %d MHz%s\n",
                           hotspotC, edgeC, curGfxClk, currentCapMhz,
                           isThrottlingByScript ? " (limitado)" : "");
                    ULONGLONG now = GetTickCount64();
                    if (lastOkLog == 0 || (now - lastOkLog) >= LOG_OK_INTERVAL_MS) {
                        lastOkLog = now;
                        WriteLogLine("[OK] Hotspot: %.1f C | Edge: %.1f C | Clock real: %d MHz | Teto: %d MHz%s",
                                     hotspotC, edgeC, curGfxClk, currentCapMhz,
                                     isThrottlingByScript ? " (limitado)" : "");
                    }
                }
            } else {
                printf("Aviso: sensor ADL_PMLOG_TEMPERATURE_HOTSPOT nao reportado.\n");
            }
        } else {
            printf("Aviso: falha ao consultar PMLog.\n");
        }

        Sleep(POLL_INTERVAL_MS);
    }

    if (currentCapMhz != originalCapMhz) {
        printf("\nRestaurando clock maximo original (%d MHz)...\n", originalCapMhz);
        SetGfxMaxClock(ctx, adapterIdx, numInitFeatures, originalCapMhz, 0);
    }

    pADL2_Main_Control_Destroy(ctx);
    FreeLibrary(hDll);
    printf("Encerrado com seguranca.\n");
    WriteLogLine("=== Encerrado com seguranca ===");
    return 0;
}
