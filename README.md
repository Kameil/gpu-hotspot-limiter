# GPU Hotspot Limiter (AMD / Windows)

Utilitário em C puro para Windows que monitora a temperatura de **hotspot** de GPUs AMD (Overdrive 8) via `atiadlxx.dll` (AMD Display Library - ADL) e reduz gradualmente o clock máximo (`OD8_GFXCLK_FMAX`) quando o hotspot atinge **105 °C**, com **auto-update via GitHub Releases**.

## Como funciona

- Carrega `atiadlxx.dll` dinamicamente em tempo de execução (sem depender de `.lib` externo).
- Lê `ADL_PMLOG_TEMPERATURE_HOTSPOT` (sensor `27`) a cada `1000 ms` via `ADL2_New_QueryPMLogData_Get`.
- Consulta os limites seguros (`minValue`, `maxValue`, `defaultValue`) de `OD8_GFXCLK_FMAX` via `ADL2_Overdrive8_Init_SettingX2_Get`.
- Controle com histerese para evitar oscilações constantes:
  - **Hotspot ≥ 105 °C**: reduz `OD8_GFXCLK_FMAX` em `50 MHz` por ciclo (até o mínimo seguro).
  - **100 °C ≤ Hotspot < 105 °C**: mantém o teto atual.
  - **Hotspot < 100 °C**: recupera `+25 MHz` por ciclo até o valor original.
- Ao encerrar com `Ctrl+C`, restaura o limite de clock original.

## Auto-update

Ao iniciar e a cada **6 horas**, o executável consulta automaticamente:

```
https://api.github.com/repos/desenrolado-s/gpu-hotspot-limiter/releases/latest
```

Se houver uma tag mais nova (`vX.Y.Z`) com `gpu_hotspot_limiter.exe` anexado:
1. Baixa o novo executável para `gpu_hotspot_limiter.exe.new` e valida o cabeçalho `MZ`.
2. Renomeia o executável atual para `.old`, move o `.new` para o lugar e reinicia automaticamente.
3. Na inicialização seguinte, remove o `.old`.

## Compilação (Windows 64-bit)

Com **MSYS2 UCRT64 / MinGW64** (GCC):

```bash
gcc -O2 -Wall gpu_hotspot_limiter.c -o gpu_hotspot_limiter.exe -lwinhttp
```

## Publicar nova versão

1. Atualize `#define APP_VERSION "vX.Y.Z"` em `gpu_hotspot_limiter.c`.
2. Faça commit e crie a tag correspondente:
   ```bash
   git tag vX.Y.Z
   git push origin main --tags
   ```
O GitHub Actions (`.github/workflows/release.yml`) compila o `gpu_hotspot_limiter.exe` e publica o Release automaticamente.

## Execução

Execute o `gpu_hotspot_limiter.exe` **como Administrador** (o driver da AMD exige privilégios elevados para aplicar alterações via Overdrive 8).

## Avisos

- Compatível com GPUs AMD que suportam **Overdrive 8** (ex.: RX 5000 / RX 6000 / RX 7000) e driver 64-bit (`atiadlxx.dll`).
- Antes de usar sob carga pesada, recomenda-se testar com valores menores (ex.: `HOTSPOT_LIMIT_C = 70.0` e `HOTSPOT_RECOVER_C = 65.0`) para confirmar que o driver aceita `ADL2_Overdrive8_Setting_Set` sem erros.
- Se o hotspot atingir 105 °C com frequência, vale revisar curva de fan, fluxo de ar do gabinete ou pasta térmica.
