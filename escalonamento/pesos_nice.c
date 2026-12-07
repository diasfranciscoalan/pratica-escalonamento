/*
 * pesos_nice.c — quanto de CPU cada valor de nice compra no Linux (Prática 1, Parte B)
 *
 * Compilar:  gcc -Wall -Wextra -O2 -o pesos_nice pesos_nice.c
 * Executar:  ./pesos_nice SEGUNDOS NICE1 NICE2 [NICE3 ...]
 *   ex.:     ./pesos_nice 5 0 0        dois processos iguais
 *            ./pesos_nice 5 0 5        nice 0 contra nice 5
 *            ./pesos_nice 5 0 -5       nice negativo (precisa de CAP_SYS_NICE)
 *
 * O programa cria um processo filho por valor de nice, prende todos na CPU 0
 * (para que disputem a MESMA CPU) e deixa cada um calculando por SEGUNDOS.
 * No fim compara o tempo de CPU que cada um recebeu com o que o escalonador
 * justo do Linux (CFS até o 6.5, EEVDF do 6.6 em diante) promete: a fatia de
 * cada processo é proporcional ao seu PESO, e o peso vem do nice.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define MAXF 8

/* Tabela sched_prio_to_weight do kernel (kernel/sched/core.c), nice -20 .. 19.
 * nice 0 vale 1024; cada nível de nice muda o peso em cerca de 1,25x. */
static const int PESO[40] = {
    /* -20 */ 88761, 71755, 56483, 46273, 36291,
    /* -15 */ 29154, 23254, 18705, 14949, 11916,
    /* -10 */  9548,  7620,  6100,  4904,  3906,
    /*  -5 */  3121,  2501,  1991,  1586,  1277,
    /*   0 */  1024,   820,   655,   526,   423,
    /*   5 */   335,   272,   215,   172,   137,
    /*  10 */   110,    87,    70,    56,    45,
    /*  15 */    36,    29,    23,    18,    15,
};
static int peso_de(int nice) { return PESO[nice + 20]; }

typedef struct {
    pid_t pid;
    int nice_pedido, nice_obtido;
    double cpu_s;               /* tempo de CPU recebido */
    long voluntarias, involuntarias;
    long peso_proc;             /* se.load.weight de /proc/self/sched (-1 se não houver).
                                 * Em 64 bits o kernel guarda o peso multiplicado por 1024. */
} Resultado;

static double agora(clockid_t c) {
    struct timespec ts;
    clock_gettime(c, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

/* Lê um campo numérico de /proc/self/sched. Esse arquivo é de depuração do
 * escalonador; alguns kernels não o oferecem, e aí devolvemos -1. */
static long campo_sched(const char *nome) {
    FILE *f = fopen("/proc/self/sched", "r");
    char linha[256];
    long v = -1;
    if (!f) return -1;
    while (fgets(linha, sizeof linha, f))
        if (!strncmp(linha, nome, strlen(nome))) {
            char *dp = strchr(linha, ':');
            if (dp) v = (long)atof(dp + 1);
            break;
        }
    fclose(f);
    return v;
}

int main(int argc, char **argv) {
    if (argc < 4) {
        fprintf(stderr, "uso: %s SEGUNDOS NICE1 NICE2 [NICE3 ...]\n", argv[0]);
        return 1;
    }
    double dur = atof(argv[1]);
    int n = argc - 2;
    if (n > MAXF) n = MAXF;

    /* Resultados em memória compartilhada: os filhos escrevem, o pai lê. */
    Resultado *r = mmap(NULL, sizeof(Resultado) * MAXF, PROT_READ | PROT_WRITE,
                        MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (r == MAP_FAILED) { perror("mmap"); return 1; }

    /* Prende este processo na CPU 0. Os filhos herdam a afinidade no fork(). */
    cpu_set_t cpus;
    CPU_ZERO(&cpus);
    CPU_SET(0, &cpus);
    if (sched_setaffinity(0, sizeof cpus, &cpus) < 0) { perror("sched_setaffinity"); return 1; }

    int largada[2];                      /* pipe usado como "tiro de largada" */
    if (pipe(largada) < 0) { perror("pipe"); return 1; }

    for (int i = 0; i < n; i++) {
        int nice_pedido = atoi(argv[i + 2]);
        if (nice_pedido < -20 || nice_pedido > 19) { fprintf(stderr, "nice fora de -20..19\n"); return 1; }
        pid_t pid = fork();
        if (pid < 0) { perror("fork"); return 1; }
        if (pid == 0) {
            close(largada[1]);

            /* Ajusta o nice deste filho. Nice negativo falha sem CAP_SYS_NICE. */
            if (setpriority(PRIO_PROCESS, 0, nice_pedido) < 0) {
                fprintf(stderr, "filho %d: setpriority(nice=%d): %s\n", i, nice_pedido, strerror(errno));
                _exit(1);
            }

            char c;
            if (read(largada[0], &c, 1) < 0) _exit(1);   /* espera o pai fechar o pipe */

            double fim = agora(CLOCK_MONOTONIC) + dur;
            volatile unsigned long conta = 0;
            while (agora(CLOCK_MONOTONIC) < fim)
                for (int k = 0; k < 100000; k++) conta++;

            struct rusage ru;
            getrusage(RUSAGE_SELF, &ru);
            r[i].pid = getpid();
            r[i].nice_pedido = nice_pedido;
            errno = 0;
            r[i].nice_obtido = getpriority(PRIO_PROCESS, 0);
            r[i].cpu_s = agora(CLOCK_PROCESS_CPUTIME_ID);
            r[i].voluntarias = ru.ru_nvcsw;
            r[i].involuntarias = ru.ru_nivcsw;
            r[i].peso_proc = campo_sched("se.load.weight");
            _exit(0);
        }
    }

    close(largada[1]);                   /* largada: todos os read() retornam 0 */
    close(largada[0]);
    int falhas = 0, st;
    for (int i = 0; i < n; i++) {
        wait(&st);
        if (!WIFEXITED(st) || WEXITSTATUS(st) != 0) falhas++;
    }
    if (falhas) {
        fprintf(stderr, "%d filho(s) falharam. Nice negativo exige privilégio (CAP_SYS_NICE).\n", falhas);
        return 1;
    }

    double soma_cpu = 0, soma_peso = 0;
    for (int i = 0; i < n; i++) { soma_cpu += r[i].cpu_s; soma_peso += peso_de(r[i].nice_obtido); }

    printf("%d processos na CPU 0 por %.1f s\n", n, dur);
    printf("%-7s %4s %6s %13s %7s %9s %10s %8s\n", "pid", "nice", "peso", "peso(/proc)",
           "CPU(s)", "%medido", "%esperado", "invol.");
    for (int i = 0; i < n; i++) {
        double medido = 100.0 * r[i].cpu_s / soma_cpu;

        /* porcentagem esperada = peso deste processo / soma dos pesos x 100 */
        double esperado = 100.0 * peso_de(r[i].nice_obtido) / soma_peso;

        char pp[24];
        if (r[i].peso_proc < 0) snprintf(pp, sizeof pp, "indisponível");
        else snprintf(pp, sizeof pp, "%ld", r[i].peso_proc / (sizeof(long) == 8 ? 1024 : 1));
        printf("%-7d %4d %6d %13s %7.2f %8.1f%% %9.1f%% %8ld\n", r[i].pid, r[i].nice_obtido,
               peso_de(r[i].nice_obtido), pp, r[i].cpu_s, medido, esperado, r[i].involuntarias);
    }
    return 0;
}
