// ============================================================================
// PES 2017 - Editor de Transferencias  (v2.2: transferir, SO ID RAM, AGENTE LIVRE e CAMISOLAS)
//
// Estrutura confirmada no data.dat real da Master League:
//   Bloco de time (1312 bytes, a partir de 0x50):
//       +0x000 ID do time | +0x004 nome | +0x0F8 32 slots de 8 bytes [4 bytes][ID do jogador]
//       +0x1FC ID do TREINADOR do time | +0x200 32 camisolas (1 byte por posicao do plantel)
//       +0x329 contador: (byte >> 1) = n.o de jogadores; o bit 0 e outro campo e NAO se mexe
//   Tabela de treinadores (a partir de 0xD08DC, registos de 0x278):
//       +0x00 indice | +0x04 ID | +0x08 nome | +0x21C array de 32 bytes
//       O array e a ORDEM TACTICA: cada valor e a POSICAO (0..31) do jogador no plantel; FF = vazio.
//       Pode trazer entradas a mais (posicoes vazias a seguir ao ultimo jogador).
//   RAM do jogo (bloco de jogador de 0xE0): +0x08/+0x0C ID do jogador, +0x10 nome,
//       +0x80 ID da equipa (o que se altera; agente livre = FF FF FF FF),
//       +0xA8/+0xAC copias (preservadas).
// ============================================================================
#define NOMINMAX

#ifndef SEM_GUI
#include <SFML/Graphics.hpp>
#include <windows.h>
#include <commdlg.h>
#include <tlhelp32.h>
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// ============================================================
// CONSTANTES
// ============================================================
constexpr std::size_t EDIT_START    = 120;
constexpr std::size_t EDIT_ENTRY    = 188;
constexpr std::size_t EDIT_NAME_OFF = 52;
constexpr std::size_t EDIT_NAME_LEN = 32;
constexpr std::size_t EDIT_END      = 3948120;

constexpr std::size_t ML_TEAMS_START = 80;
constexpr std::size_t ML_TEAM_ENTRY  = 1312;
constexpr std::size_t ML_NAME_OFF    = 4;
constexpr std::size_t ML_NAME_LEN    = 64;
constexpr std::size_t ML_SLOTS_OFF   = 248;
constexpr std::size_t ML_SLOT_SIZE   = 8;
constexpr std::size_t ML_SLOTS_MAX   = 32;
constexpr std::size_t ML_TEAMS_END   = 854192;
constexpr std::size_t ML_TEAM_COACH_ID_OFF = 0x1FC;   // ID do treinador do time
constexpr std::size_t ML_TEAM_SHIRTS_OFF   = 0x200;   // 32 camisolas
constexpr std::size_t ML_CONTADOR_PADRAO   = 809;     // 0x329

constexpr std::size_t ML_COACH_START       = 0xD08DC;
constexpr std::size_t ML_COACH_ENTRY       = 0x278;
constexpr std::size_t ML_COACH_NAME_OFF    = 0x08;
constexpr std::size_t ML_COACH_NAME_LEN    = 64;
constexpr std::size_t ML_COACH_INDEX_OFF   = 0x21C;
constexpr std::size_t ML_COACH_ARRAY_COUNT = 32;
static_assert(0xD08DC + ML_COACH_INDEX_OFF == 0xD0AF8, "array do 1.o treinador");
static_assert(0xD0B54 + ML_COACH_INDEX_OFF == 0xD0D70, "array do 2.o treinador");

constexpr std::size_t RAM_PLAYER_BLOCK_SIZE = 0xE0;
constexpr std::size_t RAM_PLAYER_ID_A_OFF   = 0x08;
constexpr std::size_t RAM_PLAYER_ID_B_OFF   = 0x0C;
constexpr std::size_t RAM_PLAYER_NAME_OFF   = 0x10;
constexpr std::size_t RAM_TEAM_ID_OFF       = 0x80;   // ID do time no bloco do jogador (FF FF FF FF = agente livre)
constexpr std::size_t RAM_TEAM_COPY1_OFF    = 0xA8;   // preservado
constexpr std::size_t RAM_TEAM_COPY2_OFF    = 0xAC;   // preservado
constexpr std::uint32_t ID_AGENTE_LIVRE    = 0xFFFFFFFFu;

using SlotML = std::array<std::uint8_t, ML_SLOT_SIZE>;

// ============================================================
// UTILITARIOS
// ============================================================
class FicheiroBinario {
public:
    std::string caminho;
    std::vector<std::uint8_t> dados;
    bool carregado = false;

    bool abrir(const std::string& caminhoFicheiro) {
        std::ifstream ficheiro(caminhoFicheiro, std::ios::binary);
        if (!ficheiro) return false;
        ficheiro.seekg(0, std::ios::end);
        const std::streampos fim = ficheiro.tellg();
        if (fim == std::streampos(-1)) return false;
        const auto tamanho = static_cast<std::streamoff>(fim);
        if (tamanho < 0 || tamanho > 256LL * 1024 * 1024) return false;
        std::vector<std::uint8_t> temporario(static_cast<std::size_t>(tamanho));
        ficheiro.seekg(0, std::ios::beg);
        if (!temporario.empty()) {
            ficheiro.read(reinterpret_cast<char*>(temporario.data()), static_cast<std::streamsize>(temporario.size()));
            if (!ficheiro) return false;
        }
        caminho = caminhoFicheiro;
        dados = std::move(temporario);
        carregado = true;
        return true;
    }

    bool salvarComo(const std::string& destino) const {
        if (!carregado || destino.empty()) return false;
        std::ofstream ficheiro(destino, std::ios::binary | std::ios::trunc);
        if (!ficheiro) return false;
        if (!dados.empty())
            ficheiro.write(reinterpret_cast<const char*>(dados.data()), static_cast<std::streamsize>(dados.size()));
        return !ficheiro.fail();
    }
};

inline std::uint32_t u32(const std::vector<std::uint8_t>& d, std::size_t p) {
    return static_cast<std::uint32_t>(d[p]) | (static_cast<std::uint32_t>(d[p + 1]) << 8) |
           (static_cast<std::uint32_t>(d[p + 2]) << 16) | (static_cast<std::uint32_t>(d[p + 3]) << 24);
}
inline std::uint32_t lerU32Local(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}
inline void escreverU32Local(std::uint8_t* p, std::uint32_t v) {
    for (int b = 0; b < 4; ++b) p[b] = static_cast<std::uint8_t>((v >> (8 * b)) & 0xFF);
}

bool lerU32LE(const std::vector<std::uint8_t>& dados, std::size_t offset, std::uint32_t& valor) {
    if (offset > dados.size() || dados.size() - offset < 4) return false;
    valor = u32(dados, offset);
    return true;
}

std::string hex32(std::uint32_t valor) {
    std::ostringstream ss;
    ss << "0x" << std::uppercase << std::hex << valor;
    return ss.str();
}
std::string hexPtr(std::uint64_t valor) {
    std::ostringstream ss;
    ss << "0x" << std::uppercase << std::hex << valor;
    return ss.str();
}

std::string limparTextoFixo(const std::vector<std::uint8_t>& dados, std::size_t offset, std::size_t tamanho) {
    if (offset > dados.size() || dados.size() - offset < tamanho) return {};
    std::string resultado;
    for (std::size_t i = 0; i < tamanho; ++i) {
        const unsigned char c = dados[offset + i];
        if (c == 0) break;
        if (c >= 32 && c <= 126) resultado.push_back(static_cast<char>(c));
    }
    const std::size_t primeiro = resultado.find_first_not_of(" \t\r\n");
    if (primeiro == std::string::npos) return {};
    const std::size_t ultimo = resultado.find_last_not_of(" \t\r\n");
    return resultado.substr(primeiro, ultimo - primeiro + 1);
}

std::string normalizarPesquisa(const std::string& valor) {
    std::string resultado;
    bool espacoPendente = false;
    for (unsigned char c : valor) {
        if (std::isalnum(c)) {
            if (espacoPendente && !resultado.empty()) resultado.push_back(' ');
            resultado.push_back(static_cast<char>(std::tolower(c)));
            espacoPendente = false;
        } else espacoPendente = true;
    }
    return resultado;
}
bool correspondePesquisa(const std::string& texto, const std::string& pesquisa) {
    const std::string q = normalizarPesquisa(pesquisa);
    return q.empty() || normalizarPesquisa(texto).find(q) != std::string::npos;
}

// ============================================================
// DADOS
// ============================================================
struct Team {
    std::uint32_t id = 0;
    std::string nome;
    std::size_t offset_tabela = 0;
    std::size_t indiceTabela = 0;
};
struct Player {
    std::uint32_t player_id = 0;
    std::string nome;
    std::size_t indice_slot = 0;
    std::size_t offset_slot = 0;
    std::size_t offset_player_id = 0;
};

std::map<std::uint32_t, std::string> dicionarioNomes;
std::unordered_map<std::uint32_t, std::uint32_t> ultimoIdEquipaRAM;
std::size_t mlContadorOff = ML_CONTADOR_PADRAO;
std::string resumoML   = "ML: contador +809 (padrao)";
std::string resumoEdit = "RAM: +0x80 (multi-transferencia ok) | Agente livre: FF FF FF FF";

void carregarNomesDoData(const FicheiroBinario& dataFile) {
    dicionarioNomes.clear();
    if (!dataFile.carregado) return;
    const auto& dados = dataFile.dados;
    const std::size_t limite = std::min(EDIT_END, dados.size());
    for (std::size_t pos = EDIT_START; pos + EDIT_ENTRY <= limite; pos += EDIT_ENTRY) {
        std::uint32_t pid = 0;
        if (!lerU32LE(dados, pos, pid) || pid == 0) break;
        const std::string nome = limparTextoFixo(dados, pos + EDIT_NAME_OFF, EDIT_NAME_LEN);
        if (!nome.empty()) dicionarioNomes[pid] = nome;
    }
}

std::vector<Team> encontrarTimes(const std::vector<std::uint8_t>& mlData) {
    std::vector<Team> times;
    const std::size_t limite = std::min(ML_TEAMS_END, mlData.size());
    for (std::size_t pos = ML_TEAMS_START; pos + ML_TEAM_ENTRY <= limite; pos += ML_TEAM_ENTRY) {
        std::uint32_t tid = 0;
        if (!lerU32LE(mlData, pos, tid)) break;
        if (tid == 0 || tid == 0xFFFFFFFFu) continue;
        Team t;
        t.id = tid;
        const std::string nome = limparTextoFixo(mlData, pos + ML_NAME_OFF, ML_NAME_LEN);
        t.nome = nome.empty() ? ("Equipa ID " + std::to_string(tid)) : nome;
        t.offset_tabela = pos;
        t.indiceTabela = (pos - ML_TEAMS_START) / ML_TEAM_ENTRY;
        times.push_back(std::move(t));
    }
    return times;
}

std::size_t offsetSlot(const Team& e, std::size_t i) { return e.offset_tabela + ML_SLOTS_OFF + i * ML_SLOT_SIZE; }

bool lerSlot(const std::vector<std::uint8_t>& d, std::size_t off, SlotML& s) {
    if (off > d.size() || d.size() - off < ML_SLOT_SIZE) return false;
    std::copy_n(d.begin() + static_cast<std::ptrdiff_t>(off), ML_SLOT_SIZE, s.begin());
    return true;
}
std::uint32_t idDoSlot(const SlotML& s) {
    return static_cast<std::uint32_t>(s[4]) | (static_cast<std::uint32_t>(s[5]) << 8) |
           (static_cast<std::uint32_t>(s[6]) << 16) | (static_cast<std::uint32_t>(s[7]) << 24);
}
bool slotTemJogador(const SlotML& s) { const auto id = idDoSlot(s); return id != 0 && id != 0xFFFFFFFFu; }
bool slotVazioCanonico(const SlotML& s) { return idDoSlot(s) == 0 && s[0] == 0xFF && s[1] == 0xFF; }

std::size_t contarJogadoresNoPlantel(const std::vector<std::uint8_t>& d, const Team& e) {
    std::size_t total = 0;
    for (std::size_t i = 0; i < ML_SLOTS_MAX; ++i) {
        SlotML s{};
        if (!lerSlot(d, offsetSlot(e, i), s)) break;
        if (slotTemJogador(s)) ++total;
    }
    return total;
}
std::uint8_t contadorPlantel(const std::vector<std::uint8_t>& d, const Team& e) {
    const std::size_t o = e.offset_tabela + mlContadorOff;
    return o < d.size() ? d[o] : 0;
}
std::uint8_t obterCamisola(const std::vector<std::uint8_t>& d, const Team& e, std::size_t pos) {
    if (pos >= ML_SLOTS_MAX) return 0;
    const std::size_t o = e.offset_tabela + ML_TEAM_SHIRTS_OFF + pos;
    return o < d.size() ? d[o] : 0;
}

bool alterarNumeroCamisolaML(FicheiroBinario& ml, const Team& equipa, const Player& jogador,
                             int novoNumero, std::string& resumo, std::string& erro) {
    if (!ml.carregado) { erro = "Carrega primeiro a Master League."; return false; }
    if (novoNumero < 1 || novoNumero > 99) { erro = "O numero da camisola deve estar entre 1 e 99."; return false; }
    if (jogador.indice_slot >= ML_SLOTS_MAX) { erro = "Posicao do jogador invalida no plantel."; return false; }

    const std::size_t baseCamisolas = equipa.offset_tabela + ML_TEAM_SHIRTS_OFF;
    if (baseCamisolas + ML_SLOTS_MAX > ml.dados.size()) { erro = "Tabela de camisolas fora do ficheiro."; return false; }

    SlotML slotAtual{};
    if (!lerSlot(ml.dados, offsetSlot(equipa, jogador.indice_slot), slotAtual) || idDoSlot(slotAtual) != jogador.player_id) {
        erro = "O jogador nao corresponde a posicao esperada no plantel.";
        return false;
    }

    const std::uint8_t numeroAntigo = ml.dados[baseCamisolas + jogador.indice_slot];
    if (numeroAntigo == static_cast<std::uint8_t>(novoNumero)) {
        resumo = jogador.nome + " ja usa a camisola " + std::to_string(novoNumero) + ".";
        return true;
    }

    // Verifica se outro jogador activo do mesmo plantel ja usa esse numero
    for (std::size_t i = 0; i < ML_SLOTS_MAX; ++i) {
        if (i == jogador.indice_slot) continue;
        SlotML s{};
        if (!lerSlot(ml.dados, offsetSlot(equipa, i), s) || !slotTemJogador(s)) continue;
        if (ml.dados[baseCamisolas + i] == static_cast<std::uint8_t>(novoNumero)) {
            const std::uint32_t outroId = idDoSlot(s);
            const auto it = dicionarioNomes.find(outroId);
            const std::string outroNome = (it != dicionarioNomes.end()) ? it->second : hex32(outroId);
            erro = "A camisola " + std::to_string(novoNumero) + " ja esta ocupada por " + outroNome + " em " + equipa.nome + ".";
            return false;
        }
    }

    ml.dados[baseCamisolas + jogador.indice_slot] = static_cast<std::uint8_t>(novoNumero);
    resumo = "Camisola de " + jogador.nome + " (" + equipa.nome + "): " +
             std::to_string(numeroAntigo) + " -> " + std::to_string(novoNumero) + ".";
    return true;
}

bool ajustarContadorPar(std::vector<std::uint8_t>& d, std::size_t offset, int delta) {
    if (offset >= d.size()) return false;
    const int v = d[offset];
    const int flag = v & 1;
    int n = (v >> 1) + delta / 2;
    n = std::max(0, std::min(127, n));
    d[offset] = static_cast<std::uint8_t>((n << 1) | flag);
    return true;
}

std::vector<Player> buscarJogadoresDoTime(const std::vector<std::uint8_t>& ml, const Team& e) {
    std::vector<Player> out;
    for (std::size_t i = 0; i < ML_SLOTS_MAX; ++i) {
        const std::size_t so = offsetSlot(e, i);
        SlotML s{};
        if (!lerSlot(ml, so, s)) break;
        if (!slotTemJogador(s)) continue;
        Player p;
        p.player_id = idDoSlot(s);
        p.indice_slot = i;
        p.offset_slot = so;
        p.offset_player_id = so + 4;
        const auto it = dicionarioNomes.find(p.player_id);
        p.nome = it != dicionarioNomes.end() ? it->second : ("Desconhecido [" + hex32(p.player_id) + "]");
        out.push_back(std::move(p));
    }
    return out;
}

void detectarContadorML(const std::vector<std::uint8_t>& ml, const std::vector<Team>& times) {
    mlContadorOff = ML_CONTADOR_PADRAO;
    resumoML = "ML: contador +" + std::to_string(mlContadorOff) + " (padrao)";
    if (times.size() < 5) return;
    std::vector<std::size_t> acertos(ML_TEAM_ENTRY, 0);
    std::size_t total = 0;
    for (const Team& t : times) {
        const std::size_t n = contarJogadoresNoPlantel(ml, t);
        if (n == 0) continue;
        ++total;
        for (std::size_t off = 0; off < ML_TEAM_ENTRY; ++off) {
            const std::size_t p = t.offset_tabela + off;
            if (p >= ml.size()) break;
            if ((ml[p] >> 1) == n) ++acertos[off];
        }
    }
    if (total < 5) return;
    std::size_t melhorOff = ML_CONTADOR_PADRAO, melhorN = 0;
    for (std::size_t off = 0; off < ML_TEAM_ENTRY; ++off) {
        if (off >= ML_SLOTS_OFF && off < ML_SLOTS_OFF + ML_SLOTS_MAX * ML_SLOT_SIZE) continue;
        if (off >= ML_TEAM_SHIRTS_OFF && off < ML_TEAM_SHIRTS_OFF + ML_SLOTS_MAX) continue;
        if (off < ML_NAME_OFF + ML_NAME_LEN) continue;
        if (acertos[off] > melhorN || (acertos[off] == melhorN && off == ML_CONTADOR_PADRAO)) { melhorN = acertos[off]; melhorOff = off; }
    }
    const double frac = static_cast<double>(melhorN) / static_cast<double>(total);
    if (frac >= 0.6) {
        mlContadorOff = melhorOff;
        resumoML = "ML: contador +" + std::to_string(melhorOff) + " (auto " + std::to_string(static_cast<int>(frac * 100)) + "%)";
    }
}

void calibrarTudo(const FicheiroBinario& edit, const FicheiroBinario& ml, const std::vector<Team>& times) {
    if (ml.carregado) detectarContadorML(ml.dados, times);
    resumoEdit = edit.carregado ? "RAM: +0x80 (multi-transferencia ok) | Agente livre: FF FF FF FF"
                                : "EDIT: carrega o EDIT para obter os nomes";
}

SlotML modeloSlotVazio(const std::vector<std::uint8_t>& d, const Team& e) {
    for (std::size_t i = 0; i < ML_SLOTS_MAX; ++i) {
        SlotML s{};
        if (!lerSlot(d, offsetSlot(e, i), s)) break;
        if (slotVazioCanonico(s)) return s;
    }
    SlotML v = {0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    if (e.offset_tabela + 4 <= d.size()) { v[2] = d[e.offset_tabela + 2]; v[3] = d[e.offset_tabela + 3]; }
    return v;
}

// ============================================================
// ML: ESTADO DE UMA EQUIPA
// ============================================================
using ArrayTreinador = std::array<std::uint8_t, ML_COACH_ARRAY_COUNT>;

struct EstadoEquipa {
    Team equipa;
    std::array<SlotML, ML_SLOTS_MAX> slots{};
    std::array<std::uint8_t, ML_SLOTS_MAX> camisolas{};
    int ultimo = -1;
    std::size_t coachBase = 0;
    std::uint32_t coachId = 0;
    std::string coachNome;
    ArrayTreinador ordem{};
};

bool localizarTreinador(const std::vector<std::uint8_t>& d, const Team& t, EstadoEquipa& e, std::string& erro) {
    std::uint32_t id = 0;
    if (!lerU32LE(d, t.offset_tabela + ML_TEAM_COACH_ID_OFF, id) || id == 0 || id == 0xFFFFFFFFu) {
        erro = "ID de treinador invalido no bloco de " + t.nome + "."; return false;
    }
    if (d.size() <= ML_COACH_START) { erro = "Tabela de treinadores fora do ficheiro."; return false; }
    const std::size_t total = (d.size() - ML_COACH_START) / ML_COACH_ENTRY;
    for (std::size_t i = 0; i < total; ++i) {
        const std::size_t base = ML_COACH_START + i * ML_COACH_ENTRY;
        std::uint32_t idx = 0, rid = 0;
        if (!lerU32LE(d, base, idx) || !lerU32LE(d, base + 4, rid)) break;
        if (idx != i) break;
        if (rid != id) continue;
        if (base + ML_COACH_INDEX_OFF + ML_COACH_ARRAY_COUNT > d.size()) { erro = "Registo do treinador de " + t.nome + " incompleto."; return false; }
        e.coachBase = base;
        e.coachId = id;
        e.coachNome = limparTextoFixo(d, base + ML_COACH_NAME_OFF, ML_COACH_NAME_LEN);
        if (e.coachNome.empty()) { erro = "O treinador de " + t.nome + " nao tem nome valido."; return false; }
        std::copy_n(d.begin() + static_cast<std::ptrdiff_t>(base + ML_COACH_INDEX_OFF), ML_COACH_ARRAY_COUNT, e.ordem.begin());
        return true;
    }
    erro = "Nao encontrei o treinador " + hex32(id) + " de " + t.nome + " na tabela de treinadores.";
    return false;
}

bool carregarEstadoEquipa(const std::vector<std::uint8_t>& d, const Team& t, EstadoEquipa& e, std::string& erro) {
    e.equipa = t;
    bool vazio = false;
    e.ultimo = -1;
    for (std::size_t i = 0; i < ML_SLOTS_MAX; ++i) {
        if (!lerSlot(d, offsetSlot(t, i), e.slots[i])) { erro = "Plantel de " + t.nome + " incompleto."; return false; }
        if (!slotTemJogador(e.slots[i])) vazio = true;
        else {
            if (vazio) { erro = "O plantel de " + t.nome + " tem lacunas antes de jogadores ativos."; return false; }
            e.ultimo = static_cast<int>(i);
        }
    }
    const std::size_t so = t.offset_tabela + ML_TEAM_SHIRTS_OFF;
    if (so > d.size() || d.size() - so < ML_SLOTS_MAX) { erro = "Camisolas de " + t.nome + " fora do ficheiro."; return false; }
    std::copy_n(d.begin() + static_cast<std::ptrdiff_t>(so), ML_SLOTS_MAX, e.camisolas.begin());
    if (!localizarTreinador(d, t, e, erro)) return false;
    std::array<bool, 32> vistos{};
    for (std::uint8_t v : e.ordem) {
        if (v == 0xFF) continue;
        if (v >= ML_SLOTS_MAX) { erro = "O array do treinador de " + t.nome + " tem um valor invalido: " + hex32(v) + "."; return false; }
        if (vistos[v]) { erro = "O array do treinador de " + t.nome + " repete a posicao " + std::to_string(v) + "."; return false; }
        vistos[v] = true;
    }
    return true;
}

bool gravarEstadoEquipa(std::vector<std::uint8_t>& d, const EstadoEquipa& e) {
    for (std::size_t i = 0; i < ML_SLOTS_MAX; ++i) {
        const std::size_t p = offsetSlot(e.equipa, i);
        if (p > d.size() || d.size() - p < ML_SLOT_SIZE) return false;
        std::copy(e.slots[i].begin(), e.slots[i].end(), d.begin() + static_cast<std::ptrdiff_t>(p));
    }
    const std::size_t ps = e.equipa.offset_tabela + ML_TEAM_SHIRTS_OFF;
    const std::size_t pc = e.coachBase + ML_COACH_INDEX_OFF;
    if (ps > d.size() || d.size() - ps < ML_SLOTS_MAX || pc > d.size() || d.size() - pc < ML_COACH_ARRAY_COUNT) return false;
    std::copy(e.camisolas.begin(), e.camisolas.end(), d.begin() + static_cast<std::ptrdiff_t>(ps));
    std::copy(e.ordem.begin(), e.ordem.end(), d.begin() + static_cast<std::ptrdiff_t>(pc));
    return true;
}

int indiceNoArray(const ArrayTreinador& a, int valor) {
    for (std::size_t i = 0; i < a.size(); ++i) if (a[i] == valor) return static_cast<int>(i);
    return -1;
}
void removerDoArray(ArrayTreinador& a, int idx) {
    for (std::size_t i = static_cast<std::size_t>(idx); i + 1 < a.size(); ++i) a[i] = a[i + 1];
    a.back() = 0xFF;
}

void aplicarSaidaNoArray(ArrayTreinador& a, int p, int L) {
    const int ip = indiceNoArray(a, p);
    if (p == L) { if (ip >= 0) removerDoArray(a, ip); return; }
    const int il = indiceNoArray(a, L);
    if (ip >= 0 && il >= 0) { a[static_cast<std::size_t>(il)] = static_cast<std::uint8_t>(p); removerDoArray(a, ip); }
    else if (ip < 0 && il >= 0) a[static_cast<std::size_t>(il)] = static_cast<std::uint8_t>(p);
}
bool aplicarEntradaNoArray(ArrayTreinador& a, int q) {
    if (indiceNoArray(a, q) >= 0) return true;
    const int livre = indiceNoArray(a, 0xFF);
    if (livre < 0) return false;
    a[static_cast<std::size_t>(livre)] = static_cast<std::uint8_t>(q);
    return true;
}

struct Saida { int pos = -1; SlotML slot{}; std::uint8_t camisola = 0; };

bool removerJogadorDoEstado(EstadoEquipa& e, const Player& j, const SlotML& vazio, Saida& s, std::string& erro) {
    int ocorr = 0;
    for (int i = 0; i <= e.ultimo; ++i)
        if (idDoSlot(e.slots[static_cast<std::size_t>(i)]) == j.player_id) { s.pos = i; ++ocorr; }
    if (ocorr != 1) { erro = "O jogador nao aparece exatamente uma vez no plantel de " + e.equipa.nome + "."; return false; }
    const std::size_t p = static_cast<std::size_t>(s.pos), L = static_cast<std::size_t>(e.ultimo);
    s.slot = e.slots[p];
    s.camisola = e.camisolas[p];
    aplicarSaidaNoArray(e.ordem, s.pos, e.ultimo);
    if (p != L) { e.slots[p] = e.slots[L]; e.camisolas[p] = e.camisolas[L]; }
    e.slots[L] = vazio;
    e.camisolas[L] = 0x00;
    --e.ultimo;
    return true;
}

bool adicionarJogadorAoEstado(EstadoEquipa& e, const Saida& s, std::uint8_t& numeroFinal, int& posicaoFinal, std::string& erro) {
    if (e.ultimo >= 31) { erro = e.equipa.nome + " ja tem 32 jogadores."; return false; }
    const int q = e.ultimo + 1;
    std::array<bool, 100> usados{};
    for (int i = 0; i <= e.ultimo; ++i) { const auto n = e.camisolas[static_cast<std::size_t>(i)]; if (n >= 1 && n <= 99) usados[n] = true; }
    std::uint8_t n = s.camisola;
    if (n < 1 || n > 99 || usados[n]) {
        n = 0;
        for (int c = 1; c <= 99; ++c) if (!usados[static_cast<std::size_t>(c)]) { n = static_cast<std::uint8_t>(c); break; }
        if (n == 0) { erro = "Nao ha camisola livre em " + e.equipa.nome + "."; return false; }
    }
    if (!aplicarEntradaNoArray(e.ordem, q)) { erro = "O array do treinador de " + e.equipa.nome + " esta cheio."; return false; }
    e.slots[static_cast<std::size_t>(q)] = s.slot;
    e.camisolas[static_cast<std::size_t>(q)] = n;
    e.ultimo = q;
    numeroFinal = n;
    posicaoFinal = q;
    return true;
}

bool transferirCompletoML(FicheiroBinario& ml, const Team& origem, const Team& destino, const Player& jogador,
                          std::string& resumo, std::string& erro) {
    if (!ml.carregado) { erro = "Carrega primeiro a Master League."; return false; }
    if (origem.offset_tabela == destino.offset_tabela) { erro = "Origem e destino iguais."; return false; }
    std::vector<std::uint8_t> novo = ml.dados;
    EstadoEquipa o, d;
    if (!carregarEstadoEquipa(novo, origem, o, erro) || !carregarEstadoEquipa(novo, destino, d, erro)) return false;
    if (o.ultimo < 0) { erro = "A origem nao tem jogadores."; return false; }
    if (o.coachBase == d.coachBase) { erro = "As duas equipas apontam para o mesmo treinador."; return false; }
    Saida s;
    if (!removerJogadorDoEstado(o, jogador, modeloSlotVazio(novo, origem), s, erro)) return false;
    std::uint8_t num = 0; int posNova = 0;
    if (!adicionarJogadorAoEstado(d, s, num, posNova, erro)) return false;
    if (!gravarEstadoEquipa(novo, o) || !gravarEstadoEquipa(novo, d)) { erro = "Falha ao escrever plantel/treinador."; return false; }
    const std::size_t co = origem.offset_tabela + mlContadorOff, cd = destino.offset_tabela + mlContadorOff;
    if (!ajustarContadorPar(novo, co, -2) || !ajustarContadorPar(novo, cd, +2)) { erro = "Falha ao ajustar os contadores."; return false; }
    if (contarJogadoresNoPlantel(novo, origem) + 1 != contarJogadoresNoPlantel(ml.dados, origem) ||
        contarJogadoresNoPlantel(novo, destino) != contarJogadoresNoPlantel(ml.dados, destino) + 1) { erro = "A validacao final dos plantéis falhou."; return false; }
    ml.dados = std::move(novo);
    resumo = jogador.nome + ": " + origem.nome + " -> " + destino.nome + " | posicao " + std::to_string(posNova) +
             " | camisola " + std::to_string(num) + " | treinadores: " + o.coachNome + " / " + d.coachNome;
    return true;
}

bool libertarJogadorML(FicheiroBinario& ml, const Team& origem, const Player& jogador, std::string& resumo, std::string& erro) {
    if (!ml.carregado) { erro = "Carrega primeiro a Master League."; return false; }
    std::vector<std::uint8_t> novo = ml.dados;
    EstadoEquipa o;
    if (!carregarEstadoEquipa(novo, origem, o, erro)) return false;
    if (o.ultimo < 0) { erro = "A origem nao tem jogadores."; return false; }
    Saida s;
    if (!removerJogadorDoEstado(o, jogador, modeloSlotVazio(novo, origem), s, erro)) return false;
    if (!gravarEstadoEquipa(novo, o)) { erro = "Falha ao escrever plantel/treinador."; return false; }
    if (!ajustarContadorPar(novo, origem.offset_tabela + mlContadorOff, -2)) { erro = "Falha ao ajustar o contador."; return false; }
    if (contarJogadoresNoPlantel(novo, origem) + 1 != contarJogadoresNoPlantel(ml.dados, origem)) { erro = "A validacao final do plantel falhou."; return false; }
    ml.dados = std::move(novo);
    resumo = jogador.nome + " e agente livre: saiu de " + origem.nome + " (plantel, camisola " + std::to_string(s.camisola) +
             ", treinador " + o.coachNome + "). O ID " + hex32(jogador.player_id) + " ja nao esta em nenhum time.";
    return true;
}

// ============================================================
// RAM: acesso abstrato (Windows no .exe, memoria simulada nos testes)
// ============================================================
struct MemoriaProcesso {
    virtual ~MemoriaProcesso() = default;
    virtual bool ler(std::uint64_t endereco, void* destino, std::size_t n) = 0;
    virtual bool escrever(std::uint64_t endereco, const void* origem, std::size_t n) = 0;
    virtual std::vector<std::pair<std::uint64_t, std::uint64_t>> regioes() = 0;
};

bool idsEquipaCorrespondem(std::uint32_t ram, std::uint32_t ml) {
    if (ml == 0) return true;
    if (ram == ID_AGENTE_LIVRE) return true;
    return ram == ml || (ram & 0xFFFF3FFFu) == (ml & 0xFFFF3FFFu);
}

struct BlocoRAM {
    std::uint64_t base = 0;
    std::uint32_t equipa = 0, copiaA8 = 0, copiaAC = 0;
    int pontuacao = 0;
};

bool nomePareceValido(const std::uint8_t* p, std::size_t maxLen) {
    bool temLetra = false;
    for (std::size_t i = 0; i < maxLen && p[i] != 0; ++i) {
        const unsigned char c = p[i];
        if (c < 32 || c > 126) return false;
        if (std::isalpha(c)) temLetra = true;
    }
    return temLetra;
}
bool nomesIguaisRAM(const std::uint8_t* bytes, const std::string& nome) {
    auto norm = [](const std::uint8_t* p, std::size_t n) {
        std::string r;
        for (std::size_t i = 0; i < n && p[i] != 0; ++i) { const unsigned char c = p[i]; if (std::isalnum(c)) r.push_back(static_cast<char>(std::tolower(c))); }
        return r;
    };
    const std::size_t n = std::min<std::size_t>(nome.size(), 32);
    const std::string a = norm(bytes, 32), b = norm(reinterpret_cast<const std::uint8_t*>(nome.data()), n);
    return !a.empty() && a == b;
}

bool validarBlocoJogadorRAM(MemoriaProcesso& mem, std::uint64_t bloco, const std::string& nome,
                            std::uint32_t playerId, std::uint32_t equipaOrigemML, BlocoRAM& out) {
    std::array<std::uint8_t, RAM_PLAYER_BLOCK_SIZE> b{};
    if (!mem.ler(bloco, b.data(), b.size())) return false;
    if (playerId == 0 || playerId == 0xFFFFFFFFu) return false;

    const std::uint32_t idA = lerU32Local(&b[RAM_PLAYER_ID_A_OFF]);
    const std::uint32_t idB = lerU32Local(&b[RAM_PLAYER_ID_B_OFF]);
    // Aceita se o ID estiver em +0x08 ou +0x0C (nao exige ID duplicado obrigatorio)
    if (idA != playerId && idB != playerId) return false;

    const std::uint32_t eq = lerU32Local(&b[RAM_TEAM_ID_OFF]);
    if (eq == 0) return false; // 0 nao e time nem FF FF FF FF

    out.base = bloco;
    out.equipa = eq;
    out.copiaA8 = lerU32Local(&b[RAM_TEAM_COPY1_OFF]);
    out.copiaAC = lerU32Local(&b[RAM_TEAM_COPY2_OFF]);

    int score = 10;
    if (idA == playerId && idB == playerId) score += 4; // ID duplicado ganha bonus

    const bool conhecido = !nome.empty() && nome.rfind("Desconhecido [", 0) != 0;
    if (nomePareceValido(&b[RAM_PLAYER_NAME_OFF], 32)) {
        score += 3;
        if (conhecido && nomesIguaisRAM(&b[RAM_PLAYER_NAME_OFF], nome)) score += 6;
    }

    if (eq == ID_AGENTE_LIVRE) {
        score += 2; // bloco com FF FF FF FF (agente livre)
    } else if (equipaOrigemML != 0 && idsEquipaCorrespondem(eq, equipaOrigemML)) {
        score += 5;
    } else {
        const auto it = ultimoIdEquipaRAM.find(playerId);
        if (it != ultimoIdEquipaRAM.end() && idsEquipaCorrespondem(eq, it->second)) score += 5;
    }

    if (out.copiaA8 != 0 && out.copiaA8 != 0xFFFFFFFFu && out.copiaA8 == out.copiaAC) {
        score += 2;
    }

    out.pontuacao = score;
    return true;
}

bool vizinhoPareceJogador(MemoriaProcesso& mem, std::uint64_t bloco) {
    std::array<std::uint8_t, RAM_PLAYER_BLOCK_SIZE> b{};
    if (!mem.ler(bloco, b.data(), b.size())) return false;
    const auto a = lerU32Local(&b[RAM_PLAYER_ID_A_OFF]);
    const auto c = lerU32Local(&b[RAM_PLAYER_ID_B_OFF]);
    const bool idOk = (a != 0 && a != 0xFFFFFFFFu) || (c != 0 && c != 0xFFFFFFFFu);
    return idOk && nomePareceValido(&b[RAM_PLAYER_NAME_OFF], 32);
}

std::vector<BlocoRAM> procurarBlocosJogadorRAM(MemoriaProcesso& mem, const std::string& nome,
                                               std::uint32_t playerId, std::uint32_t equipaOrigemML,
                                               std::string& erro) {
    std::vector<BlocoRAM> candidatos;
    if (playerId == 0 || playerId == 0xFFFFFFFFu) {
        erro = "ID do jogador invalido.";
        return candidatos;
    }

    constexpr std::size_t CHUNK = 1024 * 1024, MAX_SCAN = 512u * 1024 * 1024;
    std::unordered_set<std::uint64_t> vistos;
    std::uint8_t alvo[4];
    escreverU32Local(alvo, playerId);
    std::vector<std::uint8_t> buf(CHUNK + 3);
    std::size_t totalLido = 0, ocorrencias = 0;

    for (const auto& r : mem.regioes()) {
        const std::uint64_t base = r.first, fim = r.second;
        std::size_t carry = 0;
        std::uint64_t off = 0;
        while (base + off < fim && totalLido < MAX_SCAN && candidatos.size() < 128) {
            const std::size_t pedir = static_cast<std::size_t>(std::min<std::uint64_t>(CHUNK, fim - (base + off)));
            if (!mem.ler(base + off, buf.data() + carry, pedir)) {
                off += pedir;
                carry = 0;
                continue;
            }
            totalLido += pedir;
            const std::size_t total = carry + pedir;
            const std::uint64_t ini = base + off - carry;

            for (std::size_t i = 0; i + 4 <= total; ++i) {
                if (std::memcmp(&buf[i], alvo, 4) != 0) continue;
                ++ocorrencias;
                const std::uint64_t endId = ini + i;

                for (const std::size_t desl : {RAM_PLAYER_ID_A_OFF, RAM_PLAYER_ID_B_OFF}) {
                    if (endId < desl) continue;
                    const std::uint64_t bloco = endId - desl;
                    if (bloco < base || bloco + RAM_PLAYER_BLOCK_SIZE > fim) continue;
                    if (!vistos.insert(bloco).second) continue;

                    BlocoRAM c;
                    if (!validarBlocoJogadorRAM(mem, bloco, nome, playerId, equipaOrigemML, c)) continue;
                    if (bloco >= base + RAM_PLAYER_BLOCK_SIZE && vizinhoPareceJogador(mem, bloco - RAM_PLAYER_BLOCK_SIZE)) c.pontuacao += 2;
                    if (bloco + 2 * RAM_PLAYER_BLOCK_SIZE <= fim && vizinhoPareceJogador(mem, bloco + RAM_PLAYER_BLOCK_SIZE)) c.pontuacao += 2;
                    candidatos.push_back(c);
                }
            }

            carry = std::min<std::size_t>(3, total);
            if (carry) std::memmove(buf.data(), buf.data() + total - carry, carry);
            off += pedir;
        }
    }

    if (candidatos.empty()) {
        erro = ocorrencias
            ? "Encontrei o ID " + hex32(playerId) + " (" + std::to_string(ocorrencias) + " ocorrencias), mas nenhum bloco tem +0x80 != 0 valido."
            : "Nao encontrei o ID " + hex32(playerId) + " de " + nome + " na memoria do PES.";
        return candidatos;
    }

    std::sort(candidatos.begin(), candidatos.end(), [](const BlocoRAM& a, const BlocoRAM& b) {
        return a.pontuacao > b.pontuacao;
    });

    const int melhorPontuacao = candidatos.front().pontuacao;
    std::vector<BlocoRAM> melhores;
    for (const auto& c : candidatos) {
        if (c.pontuacao == melhorPontuacao) melhores.push_back(c);
    }
    return melhores;
}

bool alterarIdEquipaRAM(MemoriaProcesso& mem, const std::string& nome, std::uint32_t playerId,
                        std::uint32_t equipaOrigemML, std::uint32_t novoId,
                        std::uint64_t& enderecoCampo, std::uint32_t& anterior, std::string& erro) {
    if (novoId == 0) {
        erro = "ID de equipa invalido (0).";
        return false;
    }

    std::vector<BlocoRAM> blocos = procurarBlocosJogadorRAM(mem, nome, playerId, equipaOrigemML, erro);
    if (blocos.empty()) return false;

    std::uint8_t bytesNovoId[4];
    escreverU32Local(bytesNovoId, novoId); // FF FF FF FF quando novoId == 0xFFFFFFFFu

    int atualizados = 0;
    for (const BlocoRAM& b : blocos) {
        std::array<std::uint8_t, RAM_PLAYER_BLOCK_SIZE> antes{};
        if (!mem.ler(b.base, antes.data(), antes.size())) continue;

        const std::uint32_t idA = lerU32Local(&antes[RAM_PLAYER_ID_A_OFF]);
        const std::uint32_t idB = lerU32Local(&antes[RAM_PLAYER_ID_B_OFF]);
        if (idA != playerId && idB != playerId) continue;

        const std::uint64_t campoAtual = b.base + RAM_TEAM_ID_OFF;
        const std::uint32_t idAnterior = lerU32Local(&antes[RAM_TEAM_ID_OFF]);

        if (!mem.escrever(campoAtual, bytesNovoId, 4)) continue;

        std::array<std::uint8_t, RAM_PLAYER_BLOCK_SIZE> depois{};
        const bool leu = mem.ler(b.base, depois.data(), depois.size());
        const bool idPreservado = (lerU32Local(&depois[RAM_PLAYER_ID_A_OFF]) == idA) &&
                                  (lerU32Local(&depois[RAM_PLAYER_ID_B_OFF]) == idB);
        const bool ok = leu && lerU32Local(&depois[RAM_TEAM_ID_OFF]) == novoId && idPreservado;

        if (!ok) {
            std::uint8_t velho[4];
            escreverU32Local(velho, idAnterior);
            mem.escrever(campoAtual, velho, 4);
            continue;
        }

        if (atualizados == 0) {
            enderecoCampo = campoAtual;
            anterior = idAnterior;
        }
        ++atualizados;
    }

    if (atualizados == 0) {
        erro = "Falha ao gravar ou confirmar o ID (+0x80) no bloco do jogador na RAM.";
        return false;
    }

    ultimoIdEquipaRAM[playerId] = novoId;
    return true;
}

// ============================================================
// WINDOWS: processo, ficheiros e decrypter
// ============================================================
#ifndef SEM_GUI
std::string AbrirDialogoArquivo(const char* titulo, const char* filtro) {
    OPENFILENAMEA ofn{};
    char caminho[32768]{};
    ofn.lStructSize = sizeof(ofn); ofn.lpstrFile = caminho; ofn.nMaxFile = static_cast<DWORD>(sizeof(caminho));
    ofn.lpstrFilter = filtro; ofn.nFilterIndex = 1; ofn.lpstrTitle = titulo;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER | OFN_NOCHANGEDIR;
    return GetOpenFileNameA(&ofn) ? std::string(caminho) : std::string{};
}
std::string DialogoGuardarCopia(const char* titulo, const std::string& caminhoInicial) {
    OPENFILENAMEA ofn{};
    char caminho[32768]{};
    std::snprintf(caminho, sizeof(caminho), "%s", caminhoInicial.c_str());
    static const char filtro[] = "Ficheiros Master League (*.*)\0*.*\0Todos os ficheiros (*.*)\0*.*\0";
    ofn.lStructSize = sizeof(ofn); ofn.lpstrFile = caminho; ofn.nMaxFile = static_cast<DWORD>(sizeof(caminho));
    ofn.lpstrFilter = filtro; ofn.nFilterIndex = 1; ofn.lpstrTitle = titulo; ofn.lpstrDefExt = nullptr;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_EXPLORER | OFN_NOCHANGEDIR;
    return GetSaveFileNameA(&ofn) ? std::string(caminho) : std::string{};
}

bool protecaoLegivel(DWORD protect) {
    if (protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
    const DWORD p = protect & 0xFF;
    return p == PAGE_READONLY || p == PAGE_READWRITE || p == PAGE_WRITECOPY || p == PAGE_EXECUTE_READ ||
           p == PAGE_EXECUTE_READWRITE || p == PAGE_EXECUTE_WRITECOPY;
}

DWORD localizarProcessoPES(std::string& erro) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) { erro = "Nao foi possivel enumerar os processos do Windows."; return 0; }
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    DWORD pid = 0; bool duplicado = false;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (lstrcmpiW(pe.szExeFile, L"PES2017.exe") == 0) { if (pid) duplicado = true; pid = pe.th32ProcessID; }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    if (!pid) { erro = "PES2017.exe nao esta aberto. Entra primeiro na Master League."; return 0; }
    if (duplicado) { erro = "Ha mais de um PES2017.exe aberto. Fecha as instancias extra."; return 0; }
    return pid;
}

struct MemoriaWin : MemoriaProcesso {
    HANDLE h = nullptr;
    bool wow64 = false;
    ~MemoriaWin() override { if (h) CloseHandle(h); }
    bool abrir(std::string& erro) {
        const DWORD pid = localizarProcessoPES(erro);
        if (!pid) return false;
        h = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_VM_OPERATION, FALSE, pid);
        if (!h) { erro = "Nao consegui aceder a memoria do PES. Executa o editor como Administrador."; return false; }
        BOOL w = FALSE; if (IsWow64Process(h, &w)) wow64 = (w != FALSE);
        return true;
    }
    bool ler(std::uint64_t a, void* dst, std::size_t n) override {
        SIZE_T lidos = 0;
        return ReadProcessMemory(h, reinterpret_cast<LPCVOID>(static_cast<std::uintptr_t>(a)), dst, n, &lidos) && lidos == n;
    }
    bool escrever(std::uint64_t a, const void* src, std::size_t n) override {
        SIZE_T esc = 0;
        return WriteProcessMemory(h, reinterpret_cast<LPVOID>(static_cast<std::uintptr_t>(a)), src, n, &esc) && esc == n;
    }
    std::vector<std::pair<std::uint64_t, std::uint64_t>> regioes() override {
        std::vector<std::pair<std::uint64_t, std::uint64_t>> out;
        SYSTEM_INFO si{}; GetNativeSystemInfo(&si);
        std::uintptr_t cursor = reinterpret_cast<std::uintptr_t>(si.lpMinimumApplicationAddress);
        std::uintptr_t limite = reinterpret_cast<std::uintptr_t>(si.lpMaximumApplicationAddress);
        if (wow64) limite = std::min<std::uintptr_t>(limite, static_cast<std::uintptr_t>(0x7FFEFFFF));
        while (cursor < limite) {
            MEMORY_BASIC_INFORMATION mbi{};
            if (VirtualQueryEx(h, reinterpret_cast<LPCVOID>(cursor), &mbi, sizeof(mbi)) == 0) break;
            const std::uintptr_t base = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress);
            const std::uintptr_t fim = base + static_cast<std::uintptr_t>(mbi.RegionSize);
            if (fim <= cursor) break;
            if (mbi.State == MEM_COMMIT && protecaoLegivel(mbi.Protect) && mbi.RegionSize >= 4) out.push_back({base, fim});
            cursor = fim;
        }
        return out;
    }
};

bool alterarIdEquipaRAMWindows(const std::string& nome, std::uint32_t playerId, std::uint32_t equipaOrigemML, std::uint32_t novoId,
                               std::uint64_t& enderecoCampo, std::uint32_t& anterior, std::string& erro) {
    MemoriaWin mem;
    if (!mem.abrir(erro)) return false;
    return alterarIdEquipaRAM(mem, nome, playerId, equipaOrigemML, novoId, enderecoCampo, anterior, erro);
}

std::string diretorioDoEditor() {
    char c[MAX_PATH]{};
    const DWORD n = GetModuleFileNameA(nullptr, c, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return ".";
    std::string s(c, n);
    const std::size_t p = s.find_last_of("\\/");
    return p == std::string::npos ? "." : s.substr(0, p);
}
std::string juntarCaminho(const std::string& a, const std::string& b) {
    if (a.empty()) return b;
    const char u = a.back();
    return a + ((u == '\\' || u == '/') ? "" : "\\") + b;
}
bool existeFicheiro(const std::string& c) {
    const DWORD at = GetFileAttributesA(c.c_str());
    return at != INVALID_FILE_ATTRIBUTES && !(at & FILE_ATTRIBUTE_DIRECTORY);
}
std::string citarArgumento(const std::string& s) {
    std::string r = "\"";
    for (char c : s) { if (c == '\"') r += "\\\""; else r += c; }
    return r + "\"";
}
bool executarFerramenta(const std::string& exe, const std::string& argumentos, std::string& erro) {
    if (!existeFicheiro(exe)) { erro = "Nao encontrei " + exe + ". Coloca decrypter17.exe e encrypter17.exe junto do editor."; return false; }
    std::string linha = citarArgumento(exe) + " " + argumentos;
    std::vector<char> cmd(linha.begin(), linha.end()); cmd.push_back('\0');
    STARTUPINFOA si{}; si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    const std::string dir = diretorioDoEditor();
    if (!CreateProcessA(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi)) {
        erro = "Nao consegui executar " + exe + ". Codigo Windows: " + std::to_string(GetLastError()); return false;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD ec = 1; GetExitCodeProcess(pi.hProcess, &ec);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    if (ec != 0) { erro = "A ferramenta " + exe + " terminou com codigo " + std::to_string(ec) + "."; return false; }
    return true;
}
bool criarPastaTemporaria(std::string& pasta, std::string& erro) {
    char t[MAX_PATH]{};
    const DWORD n = GetTempPathA(MAX_PATH, t);
    if (n == 0 || n >= MAX_PATH) { erro = "Nao consegui localizar a pasta temporaria do Windows."; return false; }
    for (unsigned k = 0; k < 100; ++k) {
        pasta = std::string(t) + "PES17_Editor_" + std::to_string(GetCurrentProcessId()) + "_" + std::to_string(GetTickCount()) + "_" + std::to_string(k);
        if (CreateDirectoryA(pasta.c_str(), nullptr)) return true;
        if (GetLastError() != ERROR_ALREADY_EXISTS) break;
    }
    erro = "Nao consegui criar uma pasta temporaria para descodificar a ML."; return false;
}
bool carregarMLCriptografada(const std::string& original, FicheiroBinario& ml, std::string& pasta, std::string& erro) {
    const std::string dec = juntarCaminho(diretorioDoEditor(), "decrypter17.exe");
    if (!criarPastaTemporaria(pasta, erro)) return false;
    if (!executarFerramenta(dec, citarArgumento(original) + " " + citarArgumento(pasta), erro)) return false;
    const std::string dp = juntarCaminho(pasta, "data.dat");
    if (!existeFicheiro(dp)) { erro = "O decrypter nao criou data.dat. Confirma que escolheste uma ML do PES 2017."; return false; }
    if (!ml.abrir(dp)) { erro = "Nao consegui abrir o data.dat descodificado."; return false; }
    return true;
}
bool guardarMLCriptografada(FicheiroBinario& ml, const std::string& pasta, const std::string& original, std::string& erro) {
    if (!ml.carregado || pasta.empty()) { erro = "Carrega primeiro uma Master League encriptada."; return false; }
    const std::string dp = juntarCaminho(pasta, "data.dat");
    if (!ml.salvarComo(dp)) { erro = "Nao consegui atualizar o data.dat temporario."; return false; }
    std::string nomeBase = original;
    const std::size_t barra = nomeBase.find_last_of("\\/");
    if (barra != std::string::npos) nomeBase = nomeBase.substr(barra + 1);
    const std::size_t ponto = nomeBase.find_last_of('.');
    if (ponto != std::string::npos) nomeBase = nomeBase.substr(0, ponto);
    const std::string sug = (barra == std::string::npos ? "" : original.substr(0, barra + 1)) + nomeBase + "_editado.bcp";
    const std::string destino = DialogoGuardarCopia("Guardar copia encriptada da Master League", sug);
    if (destino.empty()) return false;
    if (_stricmp(destino.c_str(), original.c_str()) == 0) { erro = "Escolhe outro nome para preservar o save original como backup."; return false; }
    if (!executarFerramenta(juntarCaminho(diretorioDoEditor(), "encrypter17.exe"), citarArgumento(pasta) + " " + citarArgumento(destino), erro)) return false;
    if (!existeFicheiro(destino)) { erro = "O encrypter nao criou o ficheiro de saida."; return false; }
    return true;
}
#endif

// ============================================================
// INTERFACE
// ============================================================
#ifndef SEM_GUI
void desenharTexto(sf::RenderWindow& janela, const sf::Font& fonte, const std::string& conteudo, float x, float y, unsigned int tamanho, sf::Color cor) {
    sf::Text texto(fonte, conteudo, tamanho);
    texto.setPosition({x, y});
    texto.setFillColor(cor);
    janela.draw(texto);
}
void desenharBotao(sf::RenderWindow& janela, const sf::Font& fonte, const sf::FloatRect& area, const std::string& legenda, sf::Color cor, bool ativo = true) {
    sf::RectangleShape fundo(area.size);
    fundo.setPosition(area.position);
    fundo.setFillColor(ativo ? sf::Color(45, 55, 65) : sf::Color(30, 30, 35));
    fundo.setOutlineThickness(1);
    fundo.setOutlineColor(ativo ? cor : sf::Color(80, 80, 80));
    janela.draw(fundo);
    desenharTexto(janela, fonte, legenda, area.position.x + 8, area.position.y + 8, 12, ativo ? cor : sf::Color(110, 110, 110));
}
void desenharCampoPesquisa(sf::RenderWindow& janela, const sf::Font& fonte, const sf::FloatRect& area, const std::string& valor,
                           const std::string& placeholder, bool focado, sf::Color amarelo, sf::Color verde, sf::Color texto) {
    sf::RectangleShape caixa(area.size);
    caixa.setPosition(area.position);
    caixa.setFillColor(sf::Color(24, 25, 31));
    caixa.setOutlineThickness(1);
    caixa.setOutlineColor(focado ? verde : amarelo);
    janela.draw(caixa);
    desenharTexto(janela, fonte, valor.empty() ? placeholder : valor, area.position.x + 8.f, area.position.y + 5.f, 12,
                  valor.empty() ? sf::Color(135, 140, 150) : texto);
}

int main() {
    sf::RenderWindow janela(sf::VideoMode({1100, 760}), "PES 2017 - Editor de Transferencias");
    janela.setFramerateLimit(60);
    sf::Font fonte;
    if (!fonte.openFromFile("C:/Windows/Fonts/segoeui.ttf")) return 1;

    FicheiroBinario arquivoEDIT, masterLiga;
    std::string pastaTrabalhoML, caminhoMLOriginal;
    std::vector<Team> times;
    std::vector<Player> jogadoresTime;
    int timeSelecionado = -1, jogadorSelecionado = -1, indiceDestino = -1;
    bool modoTransferencia = false;
    Team equipaOrigem{};
    Player jogadorOrigem{};
    float scrollTimes = 0.f, scrollJogadores = 0.f;
    std::string mensagem = "Carrega os ficheiros.";
    std::string pesquisaEquipa, pesquisaJogador, inputCamisola;
    bool focoPesquisaEquipa = false, focoPesquisaJogador = false, focoInputCamisola = false;

    const sf::FloatRect campoPesquisaEquipa({30, 171}, {240, 27});
    const sf::FloatRect campoPesquisaJogadores({310, 171}, {760, 27});
    const sf::FloatRect btnEDIT({20, 52}, {230, 36});
    const sf::FloatRect btnML({265, 52}, {290, 36});
    const sf::FloatRect btnGuardar({570, 52}, {245, 36});

    // Barra inferior de acoes e camisola
    const sf::FloatRect campoCamisola({825, 634}, {82, 24});
    const sf::FloatRect btnMudarCamisola({913, 634}, {152, 24});
    const sf::FloatRect btnEscolher({315, 666}, {100, 30});
    const sf::FloatRect btnRAM({423, 666}, {100, 30});
    const sf::FloatRect btnCompleta({531, 666}, {120, 30});
    const sf::FloatRect btnLivreRAM({659, 666}, {112, 30});
    const sf::FloatRect btnLivreML({779, 666}, {112, 30});
    const sf::FloatRect btnCancelar({899, 666}, {100, 30});

    const sf::Color fundo(20, 20, 25), painel(35, 35, 45), verde(0, 255, 100), amarelo(255, 200, 0), ciano(0, 220, 255), vermelho(230, 70, 70), texto(210, 210, 210);

    auto atualizarJogadores = [&]() {
        jogadoresTime.clear(); jogadorSelecionado = -1; inputCamisola.clear();
        if (masterLiga.carregado && timeSelecionado >= 0 && timeSelecionado < static_cast<int>(times.size()))
            jogadoresTime = buscarJogadoresDoTime(masterLiga.dados, times[static_cast<std::size_t>(timeSelecionado)]);
        scrollJogadores = 0.f;
    };
    auto obterTimesVisiveis = [&]() {
        std::vector<std::size_t> v;
        for (std::size_t i = 0; i < times.size(); ++i) if (correspondePesquisa(times[i].nome, pesquisaEquipa)) v.push_back(i);
        return v;
    };
    auto obterJogadoresVisiveis = [&]() {
        std::vector<std::size_t> v;
        for (std::size_t i = 0; i < jogadoresTime.size(); ++i) if (correspondePesquisa(jogadoresTime[i].nome, pesquisaJogador)) v.push_back(i);
        return v;
    };
    auto mostrarTimePorId = [&](std::uint32_t id) {
        times = encontrarTimes(masterLiga.dados);
        timeSelecionado = -1;
        for (std::size_t i = 0; i < times.size(); ++i) if (times[i].id == id) { timeSelecionado = static_cast<int>(i); break; }
        modoTransferencia = false; indiceDestino = -1;
        atualizarJogadores();
    };
    auto aplicarMudancaCamisola = [&]() {
        if (!masterLiga.carregado || timeSelecionado < 0 || jogadorSelecionado < 0 || modoTransferencia) return;
        if (inputCamisola.empty()) {
            mensagem = "Erro: Digita um numero de camisola entre 1 e 99.";
            return;
        }
        int num = 0;
        try { num = std::stoi(inputCamisola); } catch (...) { num = 0; }
        std::string erro, resumo;
        const Team& eq = times[static_cast<std::size_t>(timeSelecionado)];
        const Player& jog = jogadoresTime[static_cast<std::size_t>(jogadorSelecionado)];
        if (alterarNumeroCamisolaML(masterLiga, eq, jog, num, resumo, erro)) {
            mensagem = "OK: " + resumo + " Clica GUARDAR ML para exportar.";
        } else {
            mensagem = "Erro: " + erro;
        }
    };

    while (janela.isOpen()) {
        while (const auto evento = janela.pollEvent()) {
            if (evento->is<sf::Event::Closed>()) janela.close();

            if (const auto* entrada = evento->getIf<sf::Event::TextEntered>()) {
                const auto codigo = entrada->unicode;
                if (focoPesquisaEquipa || focoPesquisaJogador) {
                    std::string& campo = focoPesquisaEquipa ? pesquisaEquipa : pesquisaJogador;
                    if (codigo == 8) { if (!campo.empty()) campo.pop_back(); }
                    else if (codigo >= 32 && codigo <= 126 && campo.size() < 64) campo.push_back(static_cast<char>(codigo));
                    if (focoPesquisaEquipa) {
                        scrollTimes = 0.f;
                        if (modoTransferencia) { indiceDestino = -1; timeSelecionado = -1; pesquisaJogador.clear(); atualizarJogadores(); }
                    }
                    if (focoPesquisaJogador) { scrollJogadores = 0.f; jogadorSelecionado = -1; inputCamisola.clear(); }
                } else if (focoInputCamisola) {
                    if (codigo == 8) {
                        if (!inputCamisola.empty()) inputCamisola.pop_back();
                    } else if (codigo == 13) {
                        aplicarMudancaCamisola();
                    } else if (codigo >= '0' && codigo <= '9' && inputCamisola.size() < 2) {
                        inputCamisola.push_back(static_cast<char>(codigo));
                    }
                }
            }

            if (const auto* scroll = evento->getIf<sf::Event::MouseWheelScrolled>()) {
                const sf::Vector2f pos = janela.mapPixelToCoords(sf::Mouse::getPosition(janela));
                if (pos.x < 290.f) {
                    const auto v = obterTimesVisiveis();
                    scrollTimes -= scroll->delta * 25.f;
                    scrollTimes = std::clamp(scrollTimes, 0.f, std::max(0.f, static_cast<float>(v.size()) * 25.f - 480.f));
                } else if (pos.x > 300.f) {
                    const auto v = obterJogadoresVisiveis();
                    scrollJogadores -= scroll->delta * 25.f;
                    scrollJogadores = std::clamp(scrollJogadores, 0.f, std::max(0.f, static_cast<float>(v.size()) * 25.f - 405.f));
                }
            }

            if (const auto* mouse = evento->getIf<sf::Event::MouseButtonPressed>()) {
                if (mouse->button != sf::Mouse::Button::Left) continue;
                const sf::Vector2f pos = janela.mapPixelToCoords(sf::Mouse::getPosition(janela));

                if (campoPesquisaEquipa.contains(pos)) { focoPesquisaEquipa = true; focoPesquisaJogador = false; focoInputCamisola = false; continue; }
                if (campoPesquisaJogadores.contains(pos)) { focoPesquisaEquipa = false; focoPesquisaJogador = true; focoInputCamisola = false; continue; }
                if (campoCamisola.contains(pos) && !modoTransferencia && jogadorSelecionado >= 0) {
                    focoPesquisaEquipa = false; focoPesquisaJogador = false; focoInputCamisola = true; continue;
                }
                focoPesquisaEquipa = false; focoPesquisaJogador = false; focoInputCamisola = false;

                if (btnEDIT.contains(pos)) {
                    const std::string caminho = AbrirDialogoArquivo("EDIT", "DAT\0*.dat\0All\0*.*\0");
                    if (!caminho.empty() && arquivoEDIT.abrir(caminho)) {
                        carregarNomesDoData(arquivoEDIT); calibrarTudo(arquivoEDIT, masterLiga, times); atualizarJogadores();
                        mensagem = "EDIT carregado.";
                    }
                }

                if (btnML.contains(pos)) {
                    const std::string caminho = AbrirDialogoArquivo("ML encriptada", "Todos\0*.*\0");
                    if (!caminho.empty()) {
                        std::string erro, novaPasta;
                        FicheiroBinario novaML;
                        if (carregarMLCriptografada(caminho, novaML, novaPasta, erro)) {
                            masterLiga = std::move(novaML);
                            pastaTrabalhoML = novaPasta; caminhoMLOriginal = caminho;
                            times = encontrarTimes(masterLiga.dados);
                            timeSelecionado = jogadorSelecionado = indiceDestino = -1;
                            jogadoresTime.clear(); modoTransferencia = false;
                            pesquisaEquipa.clear(); pesquisaJogador.clear(); inputCamisola.clear();
                            scrollTimes = scrollJogadores = 0.f;
                            ultimoIdEquipaRAM.clear();
                            calibrarTudo(arquivoEDIT, masterLiga, times);
                            mensagem = "ML descodificada. Equipas: " + std::to_string(times.size()) + ".";
                        } else mensagem = "Erro: " + erro;
                    }
                }

                if (btnGuardar.contains(pos) && masterLiga.carregado) {
                    std::string erro;
                    if (guardarMLCriptografada(masterLiga, pastaTrabalhoML, caminhoMLOriginal, erro))
                        mensagem = "Copia da ML exportada. Sai da carreira atual e carrega a copia editada.";
                    else if (!erro.empty()) mensagem = erro;
                }

                if (btnMudarCamisola.contains(pos) && !modoTransferencia && jogadorSelecionado >= 0) {
                    aplicarMudancaCamisola();
                }

                if (btnEscolher.contains(pos) && jogadorSelecionado >= 0 && !modoTransferencia) {
                    equipaOrigem = times[static_cast<std::size_t>(timeSelecionado)];
                    jogadorOrigem = jogadoresTime[static_cast<std::size_t>(jogadorSelecionado)];
                    auto it = ultimoIdEquipaRAM.find(jogadorOrigem.player_id);
                    if (it != ultimoIdEquipaRAM.end() && it->second != ID_AGENTE_LIVRE) {
                        equipaOrigem.id = it->second;
                    }
                    modoTransferencia = true; indiceDestino = -1; timeSelecionado = -1;
                    atualizarJogadores();
                    mensagem = "SAIDA: " + jogadorOrigem.nome + ". Escolhe o destino, ou usa AGENTE LIVRE.";
                }

                // --- RAM: mudar de equipa (funciona multiplas vezes no mesmo jogador) ---
                if (btnRAM.contains(pos) && modoTransferencia && indiceDestino >= 0) {
                    std::string erro; std::uint64_t campo = 0; std::uint32_t anterior = 0;
                    const Team& dest = times[static_cast<std::size_t>(indiceDestino)];
                    if (alterarIdEquipaRAMWindows(jogadorOrigem.nome, jogadorOrigem.player_id, equipaOrigem.id, dest.id, campo, anterior, erro)) {
                        equipaOrigem = dest;
                        modoTransferencia = false;
                        mensagem = "SO RAM: " + jogadorOrigem.nome + " | " + hexPtr(campo) + " (+0x80): " + hex32(anterior) + " -> " + hex32(dest.id) + ".";
                    } else mensagem = "Erro RAM: " + erro;
                }

                // --- RAM: agente livre (FF FF FF FF no ID do time do bloco do jogador) ---
                if (btnLivreRAM.contains(pos) && modoTransferencia) {
                    std::string erro; std::uint64_t campo = 0; std::uint32_t anterior = 0;
                    if (alterarIdEquipaRAMWindows(jogadorOrigem.nome, jogadorOrigem.player_id, equipaOrigem.id, ID_AGENTE_LIVRE, campo, anterior, erro)) {
                        modoTransferencia = false;
                        mensagem = "AGENTE LIVRE (RAM): " + jogadorOrigem.nome + " | " + hexPtr(campo) + " (+0x80): " + hex32(anterior) + " -> FF FF FF FF.";
                    } else mensagem = "Erro RAM: " + erro;
                }

                // --- ML: transferir ---
                if (btnCompleta.contains(pos) && modoTransferencia && indiceDestino >= 0) {
                    std::string erro, resumo;
                    const std::uint32_t idDest = times[static_cast<std::size_t>(indiceDestino)].id;
                    if (transferirCompletoML(masterLiga, equipaOrigem, times[static_cast<std::size_t>(indiceDestino)], jogadorOrigem, resumo, erro)) {
                        mostrarTimePorId(idDest);
                        mensagem = "OK: " + resumo + ". Clica GUARDAR ML para exportar.";
                    } else mensagem = "Erro: " + erro;
                }

                // --- ML: agente livre ---
                if (btnLivreML.contains(pos) && modoTransferencia) {
                    std::string erro, resumo;
                    if (libertarJogadorML(masterLiga, equipaOrigem, jogadorOrigem, resumo, erro)) {
                        mostrarTimePorId(equipaOrigem.id);
                        mensagem = "OK: " + resumo + " Clica GUARDAR ML para exportar.";
                    } else mensagem = "Erro: " + erro;
                }

                if (btnCancelar.contains(pos) && modoTransferencia) {
                    modoTransferencia = false; timeSelecionado = -1; atualizarJogadores(); mensagem = "Cancelado.";
                }

                if (masterLiga.carregado && pos.x >= 20.f && pos.x <= 280.f && pos.y >= 165.f && pos.y <= 710.f) {
                    const auto vis = obterTimesVisiveis();
                    for (std::size_t linha = 0; linha < vis.size(); ++linha) {
                        const std::size_t i = vis[linha];
                        const float y = 207.f + static_cast<float>(linha) * 25.f - scrollTimes;
                        if (y < 205.f || y > 690.f) continue;
                        if (sf::FloatRect({20.f, y}, {260.f, 24.f}).contains(pos)) {
                            if (modoTransferencia) { indiceDestino = static_cast<int>(i); timeSelecionado = static_cast<int>(i); pesquisaJogador.clear(); atualizarJogadores(); mensagem = "Destino: " + times[i].nome + "."; }
                            else { timeSelecionado = static_cast<int>(i); pesquisaJogador.clear(); atualizarJogadores(); }
                            break;
                        }
                    }
                }

                if (timeSelecionado >= 0 && pos.x >= 300.f && pos.x <= 1080.f && pos.y >= 165.f && pos.y <= 625.f && !modoTransferencia) {
                    const auto vis = obterJogadoresVisiveis();
                    for (std::size_t linha = 0; linha < vis.size(); ++linha) {
                        const std::size_t i = vis[linha];
                        const float y = 207.f + static_cast<float>(linha) * 25.f - scrollJogadores;
                        if (y < 205.f || y > 620.f) continue;
                        if (sf::FloatRect({300.f, y}, {780.f, 24.f}).contains(pos)) {
                            jogadorSelecionado = static_cast<int>(i);
                            const std::uint8_t camAtual = obterCamisola(masterLiga.dados, times[static_cast<std::size_t>(timeSelecionado)], jogadoresTime[i].indice_slot);
                            inputCamisola = std::to_string(camAtual);
                            break;
                        }
                    }
                }
            }
        }

        janela.clear(fundo);
        desenharTexto(janela, fonte, "PES 2017 - TRANSFERENCIAS", 20, 12, 22, verde);
        desenharBotao(janela, fonte, btnEDIT, arquivoEDIT.carregado ? "EDIT ok" : "Abrir EDIT", ciano);
        desenharBotao(janela, fonte, btnML, masterLiga.carregado ? "ML ok" : "Abrir ML", verde);
        desenharBotao(janela, fonte, btnGuardar, "Guardar ML", amarelo, masterLiga.carregado);
        desenharTexto(janela, fonte, mensagem, 20, 113, 12, modoTransferencia ? vermelho : ciano);

        sf::RectangleShape pEsq({260.f, 575.f}); pEsq.setPosition({20.f, 135.f}); pEsq.setFillColor(painel); pEsq.setOutlineColor(ciano); pEsq.setOutlineThickness(1); janela.draw(pEsq);
        const auto timesVisiveis = obterTimesVisiveis();
        desenharTexto(janela, fonte, "EQUIPAS (" + std::to_string(timesVisiveis.size()) + "/" + std::to_string(times.size()) + ")", 30, 145, 15, ciano);
        desenharCampoPesquisa(janela, fonte, campoPesquisaEquipa, pesquisaEquipa, "Pesquisar equipa...", focoPesquisaEquipa, amarelo, verde, texto);
        for (std::size_t linha = 0; linha < timesVisiveis.size(); ++linha) {
            const std::size_t i = timesVisiveis[linha];
            const float y = 207.f + static_cast<float>(linha) * 25.f - scrollTimes;
            if (y < 205.f || y > 690.f) continue;
            if (static_cast<int>(i) == timeSelecionado) { sf::RectangleShape d({250.f, 23.f}); d.setPosition({25.f, y}); d.setFillColor(sf::Color(0, 90, 45)); janela.draw(d); }
            const auto n = masterLiga.carregado ? contarJogadoresNoPlantel(masterLiga.dados, times[i]) : 0;
            desenharTexto(janela, fonte, times[i].nome + " (" + std::to_string(n) + ")", 30, y + 2.f, 12, static_cast<int>(i) == timeSelecionado ? verde : texto);
        }
        if (timesVisiveis.empty()) desenharTexto(janela, fonte, "Nenhuma equipa encontrada.", 30, 212, 12, sf::Color(145, 145, 155));

        sf::RectangleShape pDir({780.f, 575.f}); pDir.setPosition({300.f, 135.f}); pDir.setFillColor(painel); pDir.setOutlineColor(verde); pDir.setOutlineThickness(1); janela.draw(pDir);

        if (timeSelecionado >= 0) {
            const Team& eq = times[static_cast<std::size_t>(timeSelecionado)];
            const auto jv = obterJogadoresVisiveis();
            desenharTexto(janela, fonte, "PLANTEL: " + eq.nome + " (" + std::to_string(jv.size()) + "/" + std::to_string(jogadoresTime.size()) +
                          ") | contador " + std::to_string(contadorPlantel(masterLiga.dados, eq)), 310, 145, 14, verde);
            desenharCampoPesquisa(janela, fonte, campoPesquisaJogadores, pesquisaJogador, "Pesquisar jogador...", focoPesquisaJogador, amarelo, verde, texto);
            for (std::size_t linha = 0; linha < jv.size(); ++linha) {
                const std::size_t i = jv[linha];
                const float y = 207.f + static_cast<float>(linha) * 25.f - scrollJogadores;
                if (y < 205.f || y > 620.f) continue;
                if (static_cast<int>(i) == jogadorSelecionado && !modoTransferencia) { sf::RectangleShape d({760.f, 23.f}); d.setPosition({305.f, y}); d.setFillColor(sf::Color(70, 70, 20)); janela.draw(d); }
                std::ostringstream l;
                l << std::setw(2) << std::setfill('0') << (i + 1) << " | Cam. " << std::setw(2) << static_cast<unsigned>(obterCamisola(masterLiga.dados, eq, jogadoresTime[i].indice_slot))
                  << " | " << jogadoresTime[i].nome << " | ID: " << hex32(jogadoresTime[i].player_id);
                desenharTexto(janela, fonte, l.str(), 310, y + 2.f, 12, texto);
            }
            if (jv.empty()) desenharTexto(janela, fonte, "Nenhum jogador encontrado.", 315, 212, 12, sf::Color(145, 145, 155));
        } else {
            desenharTexto(janela, fonte, modoTransferencia ? "Escolhe a equipa de destino, ou usa AGENTE LIVRE." : "Seleciona uma equipa na lista da esquerda.", 315, 145, 14, amarelo);
            desenharCampoPesquisa(janela, fonte, campoPesquisaJogadores, pesquisaJogador, "Pesquisar jogador...", focoPesquisaJogador, amarelo, verde, texto);
        }

        sf::RectangleShape pEdit({770.f, 74.f}); pEdit.setPosition({305.f, 628.f}); pEdit.setFillColor(sf::Color(48, 48, 58)); pEdit.setOutlineColor(amarelo); pEdit.setOutlineThickness(1); janela.draw(pEdit);
        if (modoTransferencia)
            desenharTexto(janela, fonte, "SAIDA: " + jogadorOrigem.nome + " -> " + (indiceDestino >= 0 ? times[static_cast<std::size_t>(indiceDestino)].nome : std::string("(agente livre ou escolhe destino)")), 315, 638, 12, vermelho);
        else {
            desenharTexto(janela, fonte, jogadorSelecionado >= 0 ? "Selecionado: " + jogadoresTime[static_cast<std::size_t>(jogadorSelecionado)].nome : std::string("Seleciona um jogador."), 315, 638, 12, texto);
            desenharCampoPesquisa(janela, fonte, campoCamisola, inputCamisola, "Cam 1-99", focoInputCamisola, amarelo, verde, texto);
            desenharBotao(janela, fonte, btnMudarCamisola, "MUDAR CAM. (ML)", ciano, jogadorSelecionado >= 0);
        }

        desenharBotao(janela, fonte, btnEscolher, "ESCOLHER", vermelho, !modoTransferencia && jogadorSelecionado >= 0);
        desenharBotao(janela, fonte, btnRAM, "SO ID RAM", verde, modoTransferencia && indiceDestino >= 0);
        desenharBotao(janela, fonte, btnCompleta, "TRANSFERIR ML", amarelo, modoTransferencia && indiceDestino >= 0);
        desenharBotao(janela, fonte, btnLivreRAM, "LIVRE (RAM)", ciano, modoTransferencia);
        desenharBotao(janela, fonte, btnLivreML, "LIVRE (ML)", ciano, modoTransferencia);
        desenharBotao(janela, fonte, btnCancelar, "CANCELAR", vermelho, modoTransferencia);

        desenharTexto(janela, fonte, "RAM = PES aberto, altera +0x80 no bloco do jogador (livre = FF FF FF FF). ML = edita a copia descodificada; exporta com GUARDAR.", 20, 724, 11, amarelo);
        desenharTexto(janela, fonte, resumoEdit + "   |   " + resumoML, 20, 742, 11, sf::Color(150, 150, 160));
        janela.display();
    }
    return 0;
}
#endif