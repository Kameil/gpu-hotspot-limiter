# GPU Hotspot Limiter (AMD / Windows)

Utilitário em C puro para Windows que monitora a temperatura de **hotspot** de GPUs AMD (Overdrive 8) via `atiadlxx.dll` (AMD Display Library - ADL) e reduz gradualmente o clock máximo (`OD8_GFXCLK_FMAX`) quando o hotspot atinge **105 °C**.

## Como funciona

- Carrega `atiadlxx.dll` dinamicamente em tempo de execução (sem depender de `.lib` externo).
- Lê `ADL_PMLOG_TEMPERATURE_HOTSPOT` (sensor `27`) a cada `1000 ms` via `ADL2_New_QueryPMLogData_Get`.
- Consulta os limites seguros (`minValue`, `maxValue`, `defaultValue`) de `OD8_GFXCLK_FMAX` via `ADL2_Overdrive8_Init_SettingX2_Get`.
- Controle com histerese para evitar oscilações constantes:
  - **Hotspot ≥ 105 °C**: reduz `OD8_GFXCLK_FMAX` em `50 MHz` por ciclo (até o mínimo seguro).
  - **100 °C ≤ Hotspot < 105 °C**: mantém o teto atual.
  - **Hotspot < 100 °C**: recupera `+25 MHz` por ciclo até o valor original.
- Ao encerrar com `Ctrl+C`, restaura o limite de clock original.

## Compilação (Windows 64-bit)

Com **MSYS2 MinGW64 / UCRT64** (GCC):

```bash
gcc -O2 -Wall gpu_hotspot_limiter.c -o gpu_hotspot_limiter.exe
```

## Execução

Execute o `gpu_hotspot_limiter.exe` **como Administrador** (o driver da AMD exige privilégios elevados para aplicar alterações via Overdrive 8).

## Avisos

- Compatível com GPUs AMD que suportam **Overdrive 8** (ex.: RX 5000 / RX 6000 / RX 7000) e driver 64-bit (`atiadlxx.dll`).
- Antes de usar sob carga pesada, recomenda-se testar com valores menores (ex.: `HOTSPOT_LIMIT_C = 70.0` e `HOTSPOT_RECOVER_C = 65.0`) para confirmar que o driver aceita `ADL2_Overdrive8_Setting_Set` sem erros.
- Se o hotspot atingir 105 °C com frequência, vale revisar curva de fan, fluxo de ar do gabinete ou pasta térmica.
