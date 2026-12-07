/*
 * escalona.c — simulador de escalonamento com carga individual (Prática 1)
 *
 * Compilar:  gcc -Wall -Wextra -O2 -o escalona escalona.c
 *
 * Uso:       ./escalona MATRICULA                 mostra a SUA carga, quantum e nice
 *            ./escalona MATRICULA fcfs            simula um algoritmo (fcfs sjf srtf rr prio)
 *            ./escalona MATRICULA todos           simula todos e mostra a tabela comparativa
 *            ./escalona MATRICULA perguntas       sorteia as 2 perguntas do seu vídeo
 *            ./escalona MATRICULA desafio         sorteia o desafio do vídeo (muda a cada execução)
 *
 * Opções (em qualquer posição depois da matrícula):
 *            --q=N        troca o quantum do RR
 *            --extra=C,D  acrescenta um processo P6 que chega em C com duração D
 *
 * O relógio avança de 1 em 1 unidade (tick). A cada tick o simulador:
 *   1. coloca no fim da fila de prontos quem chegou neste instante;
 *   2. decide se o processo em execução perde a CPU (preempção) e, se perder,
 *      o coloca no fim da fila (depois de quem acabou de chegar);
 *   3. se a CPU está livre, escolhe o próximo da fila;
 *   4. executa 1 tick e anota no diagrama de Gantt.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define MAXP   8
#define MAXT   256
#define OCIOSO -1

typedef struct {
    char nome[8];
    int chegada, duracao, prioridade;   /* prioridade: menor número = mais importante */
    int restante, inicio, fim;
} Proc;

typedef enum { FCFS, SJF, SRTF, RR, PRIO } Alg;
static const char *NOME_ALG[] = { "FCFS", "SJF", "SRTF", "RR", "PRIO" };

/* ---------- carga individual, gerada a partir da matrícula ---------- */

static unsigned long long semente;

static unsigned long long hash_matricula(const char *m) {
    unsigned long long h = 1469598103934665603ULL;          /* FNV-1a 64 bits */
    for (; *m; m++) { h ^= (unsigned char)*m; h *= 1099511628211ULL; }
    return h;
}

static int sorteia(int min, int max) {                      /* xorshift64 */
    semente ^= semente << 13; semente ^= semente >> 7; semente ^= semente << 17;
    return min + (int)(semente % (unsigned long long)(max - min + 1));
}

typedef struct { Proc p[MAXP]; int n, quantum, nice; unsigned conferencia; } Carga;

static Carga gera_carga(const char *matricula) {
    Carga c;
    unsigned long long h = hash_matricula(matricula);
    semente = h ? h : 1;
    c.n = 5;
    int t = 0;
    for (int i = 0; i < c.n; i++) {
        Proc *p = &c.p[i];
        snprintf(p->nome, sizeof p->nome, "P%d", i + 1);
        p->chegada = t;
        p->duracao = sorteia(1, 8);
        p->prioridade = sorteia(1, 5);
        t += sorteia(0, 3);
    }
    c.quantum = sorteia(2, 4);
    c.nice = sorteia(1, 9);
    c.conferencia = (unsigned)(h >> 48);
    return c;
}

/* ---------- fila de prontos (vetor em ordem de entrada) ---------- */

static int fila[MAXP], nfila;

static void enfileira(int i) { fila[nfila++] = i; }

static int retira(int pos) {
    int i = fila[pos];
    memmove(&fila[pos], &fila[pos + 1], (size_t)(nfila - pos - 1) * sizeof fila[0]);
    nfila--;
    return i;
}

/* Posição na fila do processo com menor 'restante' (empate: quem entrou antes). */
static int pos_menor_restante(const Proc *p) {
    int melhor = 0;
    for (int k = 1; k < nfila; k++)
        if (p[fila[k]].restante < p[fila[melhor]].restante) melhor = k;
    return melhor;
}

/* Posição na fila do processo de maior prioridade (menor número; empate: quem entrou antes). */
static int pos_maior_prioridade(const Proc *p) {
    int melhor = 0;
    for (int k = 1; k < nfila; k++)
        if (p[fila[k]].prioridade < p[fila[melhor]].prioridade) melhor = k;
    return melhor;
}

static int escolhe(Alg a, const Proc *p) {
    switch (a) {
    case FCFS: case RR:  return 0;
    case SJF:  case SRTF: return pos_menor_restante(p);
    case PRIO:            return pos_maior_prioridade(p);
    }
    return 0;
}

/* ---------- métricas de um processo ---------- */

static int retorno(const Proc *p)  { return p->fim - p->chegada; }
static int espera(const Proc *p)   { return p->inicio - p->chegada; }              /* tempo na fila */
static int resposta(const Proc *p) { return p->inicio - p->chegada; }           /* até a 1ª vez na CPU */

/* ---------- simulação ---------- */

typedef struct { double retorno, espera, resposta; int trocas, fim; } Medias;

static Medias simula(Alg a, int quantum, Proc *p, int n, int imprime) {
    int gantt[MAXT];
    int t = 0, cur = OCIOSO, fatia = 0, terminados = 0;

    nfila = 0;
    for (int i = 0; i < n; i++) { p[i].restante = p[i].duracao; p[i].inicio = p[i].fim = -1; }

    while (terminados < n && t < MAXT) {
        /* 1. chegadas */
        for (int i = 0; i < n; i++)
            if (p[i].chegada == t) enfileira(i);

        /* 2. preempção */
        if (cur != OCIOSO && nfila > 0) {
            int sai = 0;
            if (a == SRTF)      sai = p[fila[pos_menor_restante(p)]].restante < p[cur].restante;
            else if (a == RR)   sai = fatia >= quantum;
            else if (a == PRIO) sai = p[fila[pos_maior_prioridade(p)]].prioridade < p[cur].prioridade;
            if (sai) { enfileira(cur); cur = OCIOSO; }
        }

        /* 3. escolha */
        if (cur == OCIOSO && nfila > 0) {
            cur = retira(escolhe(a, p));
        }

        /* 4. executa 1 tick */
        gantt[t] = cur;
        if (cur != OCIOSO) {
            if (p[cur].inicio < 0) p[cur].inicio = t;
            p[cur].restante--;
            fatia++;
            if (p[cur].restante == 0) { p[cur].fim = t + 1; terminados++; cur = OCIOSO; }
        }
        t++;
    }

    Medias m = { 0, 0, 0, 0, t };
    for (int k = 1; k < t; k++)
        if (gantt[k] != gantt[k - 1] && gantt[k] != OCIOSO && gantt[k - 1] != OCIOSO) m.trocas++;
    for (int i = 0; i < n; i++) {
        m.retorno += retorno(&p[i]); m.espera += espera(&p[i]); m.resposta += resposta(&p[i]);
    }
    m.retorno /= n; m.espera /= n; m.resposta /= n;

    if (imprime) {
        printf("\n=== %s", NOME_ALG[a]);
        if (a == RR) printf(" (quantum %d)", quantum);
        printf(" ===\nGantt: 0");
        for (int k = 0; k < t; k++)
            if (k == t - 1 || gantt[k + 1] != gantt[k])
                printf(" [%s] %d", gantt[k] == OCIOSO ? "--" : p[gantt[k]].nome, k + 1);
        printf("\n%-4s %7s %7s %4s %4s %7s %6s %8s\n", "proc", "chegada", "duracao", "prio",
               "fim", "retorno", "espera", "resposta");
        for (int i = 0; i < n; i++)
            printf("%-4s %7d %7d %4d %4d %7d %6d %8d\n", p[i].nome, p[i].chegada, p[i].duracao,
                   p[i].prioridade, p[i].fim, retorno(&p[i]), espera(&p[i]), resposta(&p[i]));
        printf("médias: retorno %.2f  espera %.2f  resposta %.2f  trocas de contexto %d\n",
               m.retorno, m.espera, m.resposta, m.trocas);
    }
    return m;
}

/* ---------- perguntas e desafio do vídeo ---------- */

static const char *PERGUNTAS[] = {
    "Mostre no SEU código a linha em que o RR decide tirar o processo da CPU. "
    "Na sua carga, com o seu quantum, qual processo foi o primeiro a ser preemptado e em que instante?",
    "Mostre as linhas que calculam espera e resposta. Na sua carga, escolha um processo "
    "do RR com espera diferente da resposta e explique, no Gantt, de onde vem cada número.",
    "Mostre onde SJF e SRTF se diferenciam no código. Na sua carga, o SRTF fez alguma preempção? "
    "Em que instante, e qual processo tirou qual da CPU? Se não fez, por que não?",
    "Mostre a linha em que o processo preemptado volta para a fila. Se ele voltasse para o INÍCIO "
    "da fila em vez do fim, o que mudaria no seu Gantt do RR? Altere, rode e confirme.",
    "Mostre onde o código controla a fatia de tempo do RR. Usando o Gantt do código original "
    "e o do corrigido, explique o defeito que você encontrou e o que ele fazia com o quantum.",
    "Parte B: mostre na tabela PESO[] de pesos_nice.c a linha do seu nice. Calcule na frente "
    "da câmera a porcentagem esperada para nice 0 contra o seu nice e compare com a sua medição.",
};
#define NPERG (int)(sizeof PERGUNTAS / sizeof PERGUNTAS[0])

static void perguntas(const char *mat) {
    unsigned long long h = hash_matricula(mat);
    int a = (int)(h % 5);                       /* uma do simulador (0..4) */
    int b = (int)((h / 5) % (NPERG - 1));       /* outra qualquer, diferente da primeira */
    if (b >= a) b++;
    printf("\nPerguntas do seu vídeo (responda com o código aberto na tela, apontando as linhas):\n");
    printf("  %d) %s\n", a + 1, PERGUNTAS[a]);
    printf("  %d) %s\n", b + 1, PERGUNTAS[b]);
}

static void desafio(const Carga *c) {
    unsigned long long s = (unsigned long long)time(NULL) ^ ((unsigned long long)getpid() << 20);
    semente = s ? s : 7;
    int tipo = sorteia(0, 3);
    printf("\nDESAFIO (diga sua previsão em voz alta ANTES de rodar o comando):\n  ");
    switch (tipo) {
    case 0: {
        int q = c->quantum == 2 ? sorteia(3, 5) : (sorteia(0, 1) ? c->quantum - 1 : c->quantum + 2);
        printf("Rode o RR com quantum %d. Antes, preveja: a resposta média vai subir ou descer? "
               "E as trocas de contexto?\n  Comando: ./escalona MATRICULA rr --q=%d\n", q, q);
        break; }
    case 1: {
        int ch = sorteia(1, 6), d = sorteia(1, 2);
        printf("Chega um processo curto P6 em t=%d com duração %d. Preveja quando ele roda pela "
               "primeira vez no SJF e no SRTF.\n  Comandos: ./escalona MATRICULA sjf --extra=%d,%d  e  "
               "./escalona MATRICULA srtf --extra=%d,%d\n", ch, d, ch, d, ch, d);
        break; }
    case 2: {
        int ch = sorteia(0, 4), d = sorteia(6, 9);
        printf("Chega um processo longo P6 em t=%d com duração %d. Preveja qual algoritmo "
               "(FCFS ou RR) aumenta mais a espera média dos outros.\n  Comando: "
               "./escalona MATRICULA todos --extra=%d,%d\n", ch, d, ch, d);
        break; }
    default: {
        int n2 = c->nice + 3 > 19 ? 19 : c->nice + 3;
        printf("Parte B: rode pesos_nice com nice 0 contra nice %d. Preveja a porcentagem de "
               "cada um pela tabela de pesos.\n  Comando: ./pesos_nice 5 0 %d\n", n2, n2);
        break; }
    }
}

/* ---------- principal ---------- */

static void cabecalho(const char *mat, const Carga *c) {
    char host[64] = "?", quando[32];
    time_t agora = time(NULL);
    gethostname(host, sizeof host);
    strftime(quando, sizeof quando, "%Y-%m-%d %H:%M:%S", localtime(&agora));
    printf("matrícula %s · conferência %04X · execução %s · host %s · pid %d\n",
           mat, c->conferencia, quando, host, (int)getpid());
}

static void mostra_carga(const Carga *c, int n) {
    printf("\nSua carga (quantum do RR = %d, nice da Parte B = %d):\n", c->quantum, c->nice);
    printf("%-4s %7s %7s %10s\n", "proc", "chegada", "duracao", "prioridade");
    for (int i = 0; i < n; i++)
        printf("%-4s %7d %7d %10d\n", c->p[i].nome, c->p[i].chegada, c->p[i].duracao, c->p[i].prioridade);
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "uso: %s MATRICULA [fcfs|sjf|srtf|rr|prio|todos|perguntas|desafio] "
                        "[--q=N] [--extra=C,D]\n", argv[0]);
        return 1;
    }
    const char *mat = argv[1];
    Carga c = gera_carga(mat);
    int n = c.n, quantum = c.quantum;
    const char *cmd = NULL;

    for (int i = 2; i < argc; i++) {
        int ch, d;
        if (!strncmp(argv[i], "--q=", 4)) {
            quantum = atoi(argv[i] + 4);
            if (quantum < 1) { fprintf(stderr, "quantum inválido\n"); return 1; }
        } else if (sscanf(argv[i], "--extra=%d,%d", &ch, &d) == 2) {
            if (ch < 0 || d < 1 || n >= MAXP) { fprintf(stderr, "--extra inválido\n"); return 1; }
            Proc x = { .chegada = ch, .duracao = d, .prioridade = 3 };
            x.nome[0] = 'P'; x.nome[1] = (char)('1' + n);
            c.p[n++] = x;
        } else cmd = argv[i];
    }

    cabecalho(mat, &c);
    mostra_carga(&c, n);
    if (!cmd) return 0;

    if (!strcmp(cmd, "perguntas")) { perguntas(mat); return 0; }
    if (!strcmp(cmd, "desafio"))   { desafio(&c); return 0; }

    Alg algs[] = { FCFS, SJF, SRTF, RR, PRIO };
    if (!strcmp(cmd, "todos")) {
        Medias r[5];
        for (int k = 0; k < 5; k++) r[k] = simula(algs[k], quantum, c.p, n, 1);
        printf("\n=== Tabela comparativa ===\n%-10s %8s %7s %8s %7s\n",
               "algoritmo", "retorno", "espera", "resposta", "trocas");
        for (int k = 0; k < 5; k++)
            printf("%-10s %8.2f %7.2f %8.2f %7d\n", NOME_ALG[k], r[k].retorno, r[k].espera,
                   r[k].resposta, r[k].trocas);
        return 0;
    }
    for (int k = 0; k < 5; k++) {
        char nome[8];
        snprintf(nome, sizeof nome, "%s", NOME_ALG[k]);
        for (char *s = nome; *s; s++) *s = (char)(*s - 'A' + 'a');
        if (!strcmp(cmd, nome)) { simula(algs[k], quantum, c.p, n, 1); return 0; }
    }
    fprintf(stderr, "comando desconhecido: %s\n", cmd);
    return 1;
}
