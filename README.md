# Persistent Storage Engine (ED2)

Implementação de um motor de armazenamento persistente chave-valor (*Storage Engine*) desenvolvido em **C++20** para a disciplina de **Estrutura de Dados II (ED2)**.

O motor utiliza o modelo arquitetural **Bitcask** (*Append-Only Log* em disco + índice `KeyDir` em memória), mantendo todos os valores exclusivamente em disco e garantindo persistência entre reinicializações, integridade com CRC-32 (IEEE 802.3) e código enxuto e fácil de auditar.

**Repositório:** https://github.com/RyanArmond/Storage-Engine-ED2

---

## 1. Integrantes do Grupo
- Ryan Armond Airoso
- Lucas Macedo da Silva Alves
- Kaisei Namiki
- Gabriel Picciani

---

## 2. Pré-requisitos e Ambiente
- **Sistema operacional:** Linux (ambiente de referência da avaliação).
- **Linguagem:** C++20.
- **Compilador:** `g++ >= 11` (ou `clang++ >= 13`) com suporte a C++20.
- **Ferramentas:** `GNU Make`, `bash` e `python3` (usado apenas na suíte de testes e no verificador público).
- **Dependências externas:** nenhuma (*zero-dependency*).

---

## 3. Como Executar

### 3.1. Execução via `run.sh` (contrato oficial)
```bash
./run.sh --data-dir ./meu_db --input workload.jsonl --output results.jsonl
```

> **Compilação automática:** na primeira execução (ou sempre que algum arquivo `.cpp`/`.hpp` for modificado), o `run.sh` executa `make -s` automaticamente para compilar o binário `./engine` antes de rodar o workload. Também é possível compilar manualmente com `make` e limpar artefatos com `make clean`.

- Se `--data-dir` não existir, ele é criado automaticamente.
- Se `--data-dir` já existir, os dados anteriores são preservados e o índice em memória é reconstruído a partir do `data.log`.

### 3.2. Executar os Testes do Grupo
```bash
make test
# ou diretamente:
bash tests/run_tests.sh
```

### 3.3. Validação Pública (exemplo)
Com o pacote oficial de workloads públicos extraído (por exemplo, em `workload-publico-ed2/`):
```bash
./run.sh --data-dir ./data-publica --input workload-publico-ed2/workloads/public/persistence-setup.jsonl --output setup-results.jsonl
python3 workload-publico-ed2/scripts/check_results.py workload-publico-ed2/workloads/public/persistence-setup.expected.jsonl setup-results.jsonl

./run.sh --data-dir ./data-publica --input workload-publico-ed2/workloads/public/persistence-restart.jsonl --output restart-results.jsonl
python3 workload-publico-ed2/scripts/check_results.py workload-publico-ed2/workloads/public/persistence-restart.expected.jsonl restart-results.jsonl
```

---

## 4. Arquitetura e Formato dos Arquivos

```text
+---------------------------------------------+
|            Storage Engine (RAM)             |
|   KeyDir (std::unordered_map):              |
|   uint64_t key -> {record_off, val_off, sz} |
+---------------------------------------------+
           |                         ^
   PUT / DELETE (pwrite)      GET (pread @ val_off)
           v                         |
+---------------------------------------------+
|            Disco: <data-dir>/data.log       |
|   [Header 18B | Value] [Header 18B | Value] |
+---------------------------------------------+
```

### 4.1. Formato Binário (`data.log`)
Todas as operações de escrita (`PUT`) e remoção (`DELETE` com *tombstone*) são anexadas sequencialmente ao arquivo `<data-dir>/data.log`. Cada registro possui cabeçalho fixo de **18 bytes** em *Little-Endian* seguido pelos bytes do valor:

| Campo | Tamanho | Descrição |
| :--- | :---: | :--- |
| **Magic** | 1 byte | Identificador fixo (`0xED`) |
| **OpType** | 1 byte | `0x01` (`PUT`) ou `0x02` (`DELETE`) |
| **CRC32** | 4 bytes | Checksum IEEE 802.3 sobre `OpType + Key + ValSize + Payload` |
| **Key** | 8 bytes | Chave `uint64_t` (Little-Endian) |
| **ValSize** | 4 bytes | Tamanho em bytes do valor `uint32_t` (`0` para `DELETE`) |
| **Payload** | *N* bytes | Bytes brutos do valor (`N = ValSize`) |

### 4.2. Complexidade
| Operação | Tempo | I/O de Disco |
| :--- | :---: | :--- |
| `PUT(key, value)` | $O(1)$ amortizado | 1 escrita sequencial (`pwrite`) |
| `GET(key)` | $O(1)$ | 1 leitura posicional (`pread`) |
| `DELETE(key)` | $O(1)$ amortizado | 1 escrita de tombstone (18 bytes) |
| Reabertura / `VERIFY` | $O(N)$ | Leitura sequencial completa do `data.log` |

### 4.3. Persistência e Integridade
- Ao encerrar (`close()`) e antes de `verify()`, o motor chama `fdatasync()` para garantir que todos os buffers sejam persistidos em disco.
- Ao abrir um `--data-dir` existente, `recover()` percorre o `data.log` validando magic byte, tipo de operação, tamanho e CRC-32 de cada registro, reconstruindo o `KeyDir`.

---

## 5. Protocolo JSON Lines (JSONL)

Entrada (`--input`):
```json
{"id": 1, "op": "put", "key": 10, "value": "alfa"}
{"id": 2, "op": "get", "key": 10}
{"id": 3, "op": "delete", "key": 10}
{"id": 4, "op": "get", "key": 10}
{"id": 5, "op": "verify"}
```

Saída (`--output`):
```json
{"id": 1, "status": "ok"}
{"id": 2, "status": "ok", "value": "alfa"}
{"id": 3, "status": "ok"}
{"id": 4, "status": "not_found"}
{"id": 5, "status": "ok"}
```

Em caso de erro (JSON inválido, campo ausente/inválido, operação desconhecida ou corrupção detectada no `verify`):
```json
{"id": 6, "status": "error", "message": "Unknown operation: scan"}
```

---

## 6. Limitações Conhecidas
- **Índice em memória (`KeyDir`):** embora os valores fiquem exclusivamente em disco (permitindo datasets com valores muito maiores que a RAM), o mapa de chaves ativas permanece em memória. Um workload com dezenas de milhões de chaves distintas poderia pressionar a RAM.
- **Sem compactação de log:** sobrescritas e remoções apenas adicionam novos registros ao final do `data.log`, não recuperando espaço de registros obsoletos.
- **Durabilidade por sessão:** como recuperação contra queda abrupta de energia (*crash recovery*) não é requisito desta edição, o `fdatasync()` é executado no encerramento normal (`close()`) e no `verify()`, priorizando desempenho de escrita.
- **Concorrência:** o motor foi projetado para acesso sequencial em processo único (sem suporte a múltiplos escritores simultâneos no mesmo `--data-dir`).
