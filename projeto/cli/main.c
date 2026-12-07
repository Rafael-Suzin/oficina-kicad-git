/* gui/main.c -- cliente de linha de comando (primeira versao)
 *
 * Para a primeira versao, a "interface" e um CLI. Quando a GUI chegar,
 * este arquivo vira cli/main.c e gui/main.c passa a ser a versao GTK4.
 * O daemon e o protocolo ja estao preparados para receber outro cliente.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "protocolo.h"

static int conectar(const char *caminho) {
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_un addr = {0};
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, caminho, sizeof(addr.sun_path) - 1);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd); return -1;
    }
    return fd;
}

/* Le uma linha inteira (bloqueante). 0 em EOF/erro. */
static int ler_linha_bloqueante(int fd, char *buf, size_t tam) {
    size_t usado = 0;
    while (usado < tam - 1) {
        char c;
        ssize_t n = read(fd, &c, 1);
        if (n <= 0) return 0;
        if (c == '\n') {
            buf[usado] = 0;
            if (usado > 0 && buf[usado-1] == '\r') buf[usado-1] = 0;
            return 1;
        }
        buf[usado++] = c;
    }
    buf[usado] = 0;
    return 1;
}

/* Mostra uma linha vinda do daemon, redesenha o prompt. */
static void mostrar_linha(const char *linha) {
    printf("\r");

    if (strncmp(linha, "ERRO ", 5) == 0) {
        int code; char msg[MAX_LINHA];
        if (sscanf(linha + 5, "%d %511[^\n]", &code, msg) == 2)
            printf("erro %d: %s\n", code, msg);
        else
            printf("%s\n", linha);
    } else if (strncmp(linha, "OK", 2) == 0) {
        const char *rest = linha + 2;
        if (*rest == ' ') {
            rest++;
            if (strcmp(rest, "PONG") == 0)            { /* silencioso */ }
            else if (strcmp(rest, "IDENTIFICADO") == 0) { /* ja tratado */ }
            else if (strcmp(rest, "SAIR") == 0)        { /* saindo */ }
            else if (strncmp(rest, "MSG", 3) == 0)     { /* silencioso */ }
            else if (strncmp(rest, "CONVERSA ", 9) == 0)
                printf("conversa aberta com %s\n", rest + 9);
            else if (strncmp(rest, "USUARIOS", 8) == 0) {
                printf("usuarios conectados:");
                const char *p = rest + 8;
                int achou = 0;
                while (*p) {
                    while (*p == ' ') p++;
                    if (!*p) break;
                    const char *ini = p;
                    while (*p && *p != ' ') p++;
                    printf(" %.*s", (int)(p - ini), ini);
                    achou = 1;
                }
                if (!achou) printf(" nenhum");
                printf("\n");
            } else if (strncmp(rest, "ENCERRAR", 8) == 0)
                printf("conversa encerrada\n");
            else
                printf("%s\n", rest);
        }
    } else if (strncmp(linha, "SAIU ", 5) == 0) {
        printf("%s saiu\n", linha + 5);
    } else if (strncmp(linha, "ENTROU ", 7) == 0) {
        printf("%s entrou\n", linha + 7);
    } else if (strncmp(linha, "RECEBIDA ", 9) == 0) {
        char apelido[MAX_LINHA], texto[MAX_LINHA];
        if (sscanf(linha + 9, "%511s %511[^\n]", apelido, texto) == 2)
            printf("[%s] %s\n", apelido, texto);
        else
            printf("%s\n", linha);
    } else if (strncmp(linha, "CONVERSA_INICIADA ", 18) == 0) {
        printf("%s iniciou conversa\n", linha + 18);
    } else if (strncmp(linha, "INTERLOCUTOR_SAIU ", 18) == 0) {
        printf("%s saiu da conversa\n", linha + 18);
    } else {
        printf("%s\n", linha);
    }

    printf("> ");
    fflush(stdout);
}

int main(void) {
    char caminho[256];
    caminho_socket(caminho, sizeof(caminho));

    int fd = conectar(caminho);
    if (fd < 0) {
        fprintf(stderr, "nao consegui conectar em %s: %s\n",
                caminho, strerror(errno));
        fprintf(stderr, "o daemon esta rodando? tente: systemctl --user start projetod\n");
        return 1;
    }

    char apelido[MAX_LINHA];
    printf("apelido: ");
    fflush(stdout);
    if (!fgets(apelido, sizeof(apelido), stdin)) return 1;
    apelido[strcspn(apelido, "\r\n")] = 0;
    if (!apelido[0]) { fprintf(stderr, "apelido vazio\n"); return 1; }

    dprintf(fd, "IDENTIFICAR %s\n", apelido);

    char resp[MAX_LINHA];
    if (!ler_linha_bloqueante(fd, resp, sizeof(resp))) {
        fprintf(stderr, "daemon fechou a conexao\n"); return 1;
    }
    if (strncmp(resp, "OK", 2) != 0) {
        fprintf(stderr, "falha: %s\n", resp); return 1;
    }
    printf("conectado como %s\n", apelido);
    printf("comandos: /usuarios /conversar <apelido> /encerrar /sair\n");
    printf("> "); fflush(stdout);

    char recv_buf[MAX_LINHA * 2];
    size_t recv_usado = 0;
    int saindo = 0;

    while (!saindo) {
        struct pollfd fds[2] = {
            { .fd = STDIN_FILENO, .events = POLLIN },
            { .fd = fd,           .events = POLLIN },
        };
        int r = poll(fds, 2, -1);
        if (r < 0) { if (errno == EINTR) continue; perror("poll"); break; }

        if (fds[0].revents & POLLIN) {
            char linha[MAX_LINHA];
            if (!fgets(linha, sizeof(linha), stdin)) break;
            linha[strcspn(linha, "\r\n")] = 0;
            if (linha[0] == '/') {
                if (strcmp(linha, "/sair") == 0) {
                    dprintf(fd, "SAIR\n"); saindo = 1;
                } else if (strcmp(linha, "/usuarios") == 0) {
                    dprintf(fd, "USUARIOS\n");
                } else if (strcmp(linha, "/encerrar") == 0) {
                    dprintf(fd, "ENCERRAR\n");
                } else if (strncmp(linha, "/conversar", 10) == 0) {
                    const char *arg = linha + 10;
                    while (*arg == ' ') arg++;
                    if (!*arg) printf("uso: /conversar <apelido>\n");
                    else dprintf(fd, "CONVERSAR %s\n", arg);
                } else if (strcmp(linha, "/ajuda") == 0) {
                    printf("comandos: /usuarios /conversar <apelido> /encerrar /sair\n");
                } else if (strcmp(linha, "/ping") == 0) {
                    dprintf(fd, "PING\n");
                } else {
                    printf("comando desconhecido; tente /ajuda\n");
                }
            } else if (linha[0]) {
                dprintf(fd, "MSG %s\n", linha);
            }
            printf("> "); fflush(stdout);
        }

        if (fds[1].revents & POLLIN) {
            ssize_t n = read(fd, recv_buf + recv_usado,
                             sizeof(recv_buf) - recv_usado - 1);
            if (n <= 0) { printf("\ndaemon fechou a conexao\n"); break; }
            recv_usado += (size_t)n;
            recv_buf[recv_usado] = 0;

            char *ini = recv_buf;
            char *nl;
            while ((nl = strchr(ini, '\n')) != NULL) {
                *nl = 0;
                size_t len = strlen(ini);
                if (len > 0 && ini[len-1] == '\r') ini[len-1] = 0;
                mostrar_linha(ini);
                ini = nl + 1;
            }
            size_t resto = recv_usado - (size_t)(ini - recv_buf);
            if (resto > 0 && ini != recv_buf) memmove(recv_buf, ini, resto);
            recv_usado = resto;
        }
    }

    close(fd);
    return 0;
}
