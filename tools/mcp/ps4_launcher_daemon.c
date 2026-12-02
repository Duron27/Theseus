/*
 * ps4_launcher_daemon.c — Minimal PS4 remote app launcher daemon for elfldr.
 *
 * Listens on TCP port 9099 (runs inside an elfldr process, so it stays alive
 * while games and MiniApps like Remote Package Installer launch/suspend/crash).
 *
 * Line protocol:
 *   PING                 -> OK ps4_launcher 1.0
 *   STATUS               -> OK big=0x...(...) mini=0x...(...)
 *   LAUNCH <TITLE_ID>    -> resumes if already running, else sceLncUtilLaunchApp
 *   KILL <TITLE_ID|BIG|MINI> -> sceLncUtilKillApp / ForceKillApp
 *   QUIT                 -> shuts down daemon
 */

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define LAUNCHER_PORT 9099

typedef struct LncAppParam {
    uint32_t size;
    uint32_t user_id;
    uint32_t app_opt;
    uint64_t crash_report;
    uint64_t check_flag;
} LncAppParam;

int sceUserServiceInitialize(void *params);
int sceUserServiceGetForegroundUser(uint32_t *userId);
int sceUserServiceGetInitialUser(uint32_t *userId);

int sceLncUtilInitialize(void);
int32_t sceLncUtilLaunchApp(const char *titleId, const char *argv[], LncAppParam *param);
int32_t sceLncUtilResumeApp(int32_t appId, uint32_t flags);
int32_t sceLncUtilKillApp(int32_t appId);
int32_t sceLncUtilForceKillApp(int32_t appId);
int32_t sceLncUtilGetAppId(const char *titleId);
int32_t sceLncUtilGetAppIdOfBigApp(void);
int32_t sceLncUtilGetAppIdOfMiniApp(void);
int32_t sceLncUtilGetAppTitleId(int32_t appId, char *titleId);
int32_t sceLncUtilIsAppSuspended(int32_t appId, int *isSuspended);

static uint32_t get_active_user_id(void) {
    uint32_t uid = 0xFFFFFFFFu;
    if (sceUserServiceGetForegroundUser(&uid) == 0 && uid != 0xFFFFFFFFu) {
        return uid;
    }
    if (sceUserServiceGetInitialUser(&uid) == 0 && uid != 0xFFFFFFFFu) {
        return uid;
    }
    return 0xFFFFFFFFu;
}

static void send_str(int fd, const char *s) {
    size_t len = strlen(s);
    while (len > 0) {
        ssize_t n = send(fd, s, len, 0);
        if (n <= 0) break;
        s += n;
        len -= (size_t)n;
    }
}

static int handle_command(int fd, char *line) {
    char reply[256];
    char *nl = strpbrk(line, "\r\n");
    if (nl) *nl = '\0';

    if (strcmp(line, "PING") == 0) {
        send_str(fd, "OK ps4_launcher 1.0\n");
        return 0;
    }

    if (strcmp(line, "QUIT") == 0) {
        send_str(fd, "OK bye\n");
        return 1;
    }

    if (strcmp(line, "STATUS") == 0) {
        int32_t big = sceLncUtilGetAppIdOfBigApp();
        int32_t mini = sceLncUtilGetAppIdOfMiniApp();
        char big_tid[32] = "none";
        char mini_tid[32] = "none";
        if (big > 0) {
            memset(big_tid, 0, sizeof(big_tid));
            if (sceLncUtilGetAppTitleId(big, big_tid) != 0 || !big_tid[0]) {
                snprintf(big_tid, sizeof(big_tid), "unknown");
            }
        }
        if (mini > 0) {
            memset(mini_tid, 0, sizeof(mini_tid));
            if (sceLncUtilGetAppTitleId(mini, mini_tid) != 0 || !mini_tid[0]) {
                snprintf(mini_tid, sizeof(mini_tid), "unknown");
            }
        }
        snprintf(reply, sizeof(reply), "OK big=0x%x(%s) mini=0x%x(%s)\n",
                 (unsigned)big, big_tid, (unsigned)mini, mini_tid);
        send_str(fd, reply);
        return 0;
    }

    if (strncmp(line, "LAUNCH ", 7) == 0) {
        const char *tid = line + 7;
        while (*tid == ' ') tid++;
        if (!*tid || strlen(tid) > 16) {
            send_str(fd, "ERR invalid_title_id\n");
            return 0;
        }
        int32_t existing = sceLncUtilGetAppId(tid);
        if (existing > 0) {
            int32_t r = sceLncUtilResumeApp(existing, 0);
            if (r == 0) {
                snprintf(reply, sizeof(reply), "OK resumed appId=0x%x tid=%s\n",
                         (unsigned)existing, tid);
                send_str(fd, reply);
                return 0;
            }
        }
        LncAppParam param;
        memset(&param, 0, sizeof(param));
        param.size = sizeof(param);
        param.user_id = get_active_user_id();
        param.app_opt = 0;
        param.crash_report = 0;
        param.check_flag = 0;
        int32_t res = sceLncUtilLaunchApp(tid, NULL, &param);
        if (res >= 0) {
            snprintf(reply, sizeof(reply), "OK launched appId=0x%x tid=%s user=0x%x\n",
                     (unsigned)res, tid, param.user_id);
        } else {
            snprintf(reply, sizeof(reply), "ERR launch_failed=0x%x tid=%s user=0x%x\n",
                     (unsigned)res, tid, param.user_id);
        }
        send_str(fd, reply);
        return 0;
    }

    if (strncmp(line, "KILL ", 5) == 0) {
        const char *target = line + 5;
        while (*target == ' ') target++;
        int32_t appId = -1;
        if (strcmp(target, "BIG") == 0) {
            appId = sceLncUtilGetAppIdOfBigApp();
        } else if (strcmp(target, "MINI") == 0) {
            appId = sceLncUtilGetAppIdOfMiniApp();
        } else if (*target) {
            appId = sceLncUtilGetAppId(target);
        }
        if (appId <= 0) {
            snprintf(reply, sizeof(reply), "OK not_running target=%s\n", target);
            send_str(fd, reply);
            return 0;
        }
        int32_t r = sceLncUtilKillApp(appId);
        if (r != 0) {
            r = sceLncUtilForceKillApp(appId);
        }
        if (r == 0) {
            snprintf(reply, sizeof(reply), "OK killed appId=0x%x target=%s\n",
                     (unsigned)appId, target);
        } else {
            snprintf(reply, sizeof(reply), "ERR kill_failed=0x%x appId=0x%x\n",
                     (unsigned)r, (unsigned)appId);
        }
        send_str(fd, reply);
        return 0;
    }

    send_str(fd, "ERR unknown_command\n");
    return 0;
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    sceUserServiceInitialize(NULL);
    sceLncUtilInitialize();

    int srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) {
        perror("socket");
        return 1;
    }
    int opt = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(LAUNCHER_PORT);

    if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind");
        close(srv);
        return 1;
    }
    if (listen(srv, 8) < 0) {
        perror("listen");
        close(srv);
        return 1;
    }

    printf("[ps4_launcher] listening on port %d\n", LAUNCHER_PORT);
    fflush(stdout);

    int quit = 0;
    while (!quit) {
        int cli = accept(srv, NULL, NULL);
        if (cli < 0) {
            if (errno == EINTR) continue;
            break;
        }
        char buf[256];
        ssize_t n = recv(cli, buf, sizeof(buf) - 1, 0);
        if (n > 0) {
            buf[n] = '\0';
            quit = handle_command(cli, buf);
        }
        close(cli);
    }

    close(srv);
    return 0;
}
