# Como publicar uma nova versão

Este guia mostra o passo a passo para lançar uma nova versão do `gpu-hotspot-limiter` e disparar o build + Release automático no GitHub Actions (que também ativa o auto-update nos PCs que já estão rodando o programa).

## 1. Atualize a versão no código

Abra `gpu_hotspot_limiter.c` e altere a constante `APP_VERSION` (por volta da linha 9):

```c
#define APP_VERSION "v1.0.1"
```

Use sempre **Versionamento Semântico (`vMAJOR.MINOR.PATCH`)**:
- `PATCH` (`v1.0.1`): correções pequenas ou ajustes internos.
- `MINOR` (`v1.1.0`): novas funcionalidades compatíveis (ex.: novos argumentos, logs, suporte a outra opção).
- `MAJOR` (`v2.0.0`): mudanças grandes ou que alteram o comportamento esperado.

> A tag do Git e o `APP_VERSION` devem ser **iguais**. Se você publicar uma tag `v1.0.1` com `APP_VERSION` ainda em `v1.0.0`, o executável baixado vai achar que ainda está desatualizado e tentar se atualizar em loop.

## 2. Faça commit da alteração

```bash
git add gpu_hotspot_limiter.c
git commit -m "chore: bump version to v1.0.1"
```

## 3. Crie a tag e envie para o GitHub

```bash
git tag v1.0.1
git push origin main --tags
```

## 4. Acompanhe o build automático

Assim que a tag `v*` for enviada:
1. O workflow `.github/workflows/release.yml` inicia automaticamente em `windows-latest`.
2. Ele compila `gpu_hotspot_limiter.exe` com MinGW-w64 (`-lwinhttp`).
3. Publica o **Release** com o executável anexado e gera as notas da versão.

Acompanhe em:
- **Actions:** https://github.com/desenrolado-s/gpu-hotspot-limiter/actions
- **Releases:** https://github.com/desenrolado-s/gpu-hotspot-limiter/releases

## 5. Como os clientes atualizam

Qualquer instância já em execução verifica `releases/latest` **ao iniciar** e **a cada 6 horas**. Quando a nova tag for maior que o `APP_VERSION` local, ela baixa o `gpu_hotspot_limiter.exe`, valida o arquivo, substitui o executável atual e reinicia automaticamente.

## Corrigindo uma tag enviada por engano

Se precisar remover uma tag recém-criada:

```bash
git tag -d v1.0.1
git push origin --delete v1.0.1
```

Depois ajuste o necessário, recrie a tag e envie novamente com `git push origin main --tags`.
