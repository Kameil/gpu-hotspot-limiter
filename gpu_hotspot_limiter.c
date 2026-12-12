#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------------- Configuracoes do controlador ---------------- */
#define HOTSPOT_LIMIT_C       105.0   /* Comeca a limitar a partir de 105 C */
#define HOTSPOT_RECOVER_C     100.0   /* Volta a subir abaixo de 100 C      */
#define CLOCK_STEP_DOWN_MHZ   50      /* Reducao por ciclo quando quente    */
#define CLOCK_STEP_UP_MHZ     25      /* Recuperacao por ciclo quando frio  */
#define POLL_INTERVAL_MS      1000    /* Intervalo de leitura (1 segundo)   */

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
typedef int (*PFN_ADL2_Overdrive8_Init_SettingX2_Get)(ADL_CONTEXT_HANDLE, int, int*, int*, ADLOD8SingleInitSetting**);
typedef int (*PFN_ADL2_Overdrive8_Current_SettingX2_Get)(ADL_CONTEXT_HANDLE, int, int*, int**);
typedef int (*PFN_ADL2_Overdrive8_Setting_Set)(ADL_CONTEXT_HANDLE, int, void*, void*);

static PFN_ADL2_Main_Control_Create              pADL2_Main_Control_Create = NULL;
static PFN_ADL2_Main_Control_Destroy             pADL2_Main_Control_Destroy = NULL;
static PFN_ADL2_Adapter_NumberOfAdapters_Get     pADL2_Adapter_NumberOfAdapters_Get = NULL;
static PFN_ADL2_Adapter_AdapterInfo_Get          pADL2_Adapter_AdapterInfo_Get = NULL;
static PFN_ADL2_Overdrive_Caps                   pADL2_Overdrive_Caps = NULL;
static PFN_ADL2_New_QueryPMLogData_Get           pADL2_New_QueryPMLogData_Get = NULL;
static PFN_ADL2_Overdrive8_Init_SettingX2_Get    pADL2_Overdrive8_Init_SettingX2_Get = NULL;
static PFN_ADL2_Overdrive8_Current_SettingX2_Get pADL2_Overdrive8_Current_SettingX2_Get = NULL;
static PFN_ADL2_Overdrive8_Setting_Set           pADL2_Overdrive8_Setting_Set = NULL;

static volatile LONG g_running = 1;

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
    pADL2_Overdrive8_Init_SettingX2_Get = (PFN_ADL2_Overdrive8_Init_SettingX2_Get)
        GetProcAddress(hDll, "ADL2_Overdrive8_Init_SettingX2_Get");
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
            pADL2_Overdrive8_Init_SettingX2_Get &&
            pADL2_Overdrive8_Current_SettingX2_Get &&
            pADL2_Overdrive8_Setting_Set);
}

static int FindOd8Adapter(ADL_CONTEXT_HANDLE ctx, char* outName, size_t outNameSize) {
    int numAdapters = 0;
    if (pADL2_Adapter_NumberOfAdapters_Get(ctx, &numAdapters) != ADL_OK || numAdapters <= 0) {
        return -1;
    }

    size_t bufSize = (size_t)numAdapters * sizeof(AdapterInfo);
    AdapterInfo* adapters = (AdapterInfo*)calloc((size_t)numAdapters, sizeof(AdapterInfo));
    if (!adapters) return -1;

    if (pADL2_Adapter_AdapterInfo_Get(ctx, adapters, (int)bufSize) != ADL_OK) {
        free(adapters);
        return -1;
    }

    int chosen = -1;
    for (int i = 0; i < numAdapters; i++) {
        int isAmd = (adapters[i].iVendorID == 1002 || adapters[i].iVendorID == 0x1002);
        if (!isAmd || !adapters[i].iPresent) continue;

        int supported = 0, enabled = 0, odVersion = 0;
        if (pADL2_Overdrive_Caps(ctx, adapters[i].iAdapterIndex, &supported, &enabled, &odVersion) == ADL_OK) {
            if (supported && odVersion == 8) {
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
    int adapterIdx = FindOd8Adapter(ctx, gpuName, sizeof(gpuName));
    if (adapterIdx < 0) {
        printf("Erro: nenhuma GPU AMD com suporte a Overdrive 8 encontrada.\n");
        pADL2_Main_Control_Destroy(ctx);
        FreeLibrary(hDll);
        return 1;
    }

    int od8Caps = 0, numInitFeatures = 0;
    ADLOD8SingleInitSetting* initList = NULL;
    if (pADL2_Overdrive8_Init_SettingX2_Get(ctx, adapterIdx, &od8Caps, &numInitFeatures, &initList) != ADL_OK || !initList) {
        printf("Erro: falha ao obter limites iniciais do Overdrive 8.\n");
        pADL2_Main_Control_Destroy(ctx);
        FreeLibrary(hDll);
        return 1;
    }

    int minClockMhz = -1, maxClockMhz = -1, defaultClockMhz = -1;
    for (int i = 0; i < numInitFeatures; i++) {
        if (initList[i].featureID == OD8_GFXCLK_FMAX) {
            minClockMhz     = initList[i].minValue;
            maxClockMhz     = initList[i].maxValue;
            defaultClockMhz = initList[i].defaultValue;
            break;
        }
    }
    free(initList);

    if (minClockMhz <= 0 || defaultClockMhz <= 0) {
        printf("Erro: OD8_GFXCLK_FMAX nao disponivel para esta GPU.\n");
        pADL2_Main_Control_Destroy(ctx);
        FreeLibrary(hDll);
        return 1;
    }

    int numCurFeatures = 0;
    int* curList = NULL;
    int originalCapMhz = defaultClockMhz;
    if (pADL2_Overdrive8_Current_SettingX2_Get(ctx, adapterIdx, &numCurFeatures, &curList) == ADL_OK && curList) {
        if (numCurFeatures > OD8_GFXCLK_FMAX && curList[OD8_GFXCLK_FMAX] > 0) {
            originalCapMhz = curList[OD8_GFXCLK_FMAX];
        }
        free(curList);
    }

    int currentCapMhz = originalCapMhz;
    int isThrottlingByScript = 0;

    printf("GPU detectada: %s (adapter %d)\n", gpuName, adapterIdx);
    printf("Faixa OD8_GFXCLK_FMAX: %d - %d MHz (original atual: %d MHz, padrao: %d MHz)\n",
           minClockMhz, maxClockMhz, originalCapMhz, defaultClockMhz);
    printf("Monitorando Hotspot (>= %.1f C reduz, < %.1f C recupera). Pressione Ctrl+C para sair.\n\n",
           HOTSPOT_LIMIT_C, HOTSPOT_RECOVER_C);

    while (InterlockedCompareExchange(&g_running, 1, 1) == 1) {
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

                if (hotspotC >= HOTSPOT_LIMIT_C) {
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
                        printf("[AJUSTE] Hotspot: %.1f C | Edge: %.1f C | Clock real: %d MHz | Novo teto: %d MHz\n",
                               hotspotC, edgeC, curGfxClk, currentCapMhz);
                    } else {
                        printf("[ERRO ADL %d] Falha ao ajustar teto para %d MHz (execute como Administrador).\n",
                               rc, desiredCapMhz);
                    }
                } else {
                    printf("[OK] Hotspot: %.1f C | Edge: %.1f C | Clock real: %d MHz | Teto: %d MHz%s\n",
                           hotspotC, edgeC, curGfxClk, currentCapMhz,
                           isThrottlingByScript ? " (limitado)" : "");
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
    return 0;
}
```
