#include <stddef.h>
#include <stdint.h>
#include <kernel/kapi.h>
#include <kernel/colors.h>
#include <kernel/keys.h>

#define SCRIPT_BUF_SIZE  16384
#define SCRIPT_LINE_SIZE 512
#define SCRIPT_MAX_ARGS  8
#define SCRIPT_ARG_LEN   128
#define SCRIPT_MAX_DEPTH 4

typedef struct {
    int argc;
    char argv[SCRIPT_MAX_ARGS + 1][SCRIPT_ARG_LEN];
} script_env_t;

static char script_static_buf[SCRIPT_BUF_SIZE];
static script_env_t script_env;
static int script_depth;
static kapi_t *api;

static void sh_copy(char *dst, const char *src, uint32_t max)
{
    uint32_t i = 0;

    if (!dst || max == 0)
        return;

    if (!src) {
        dst[0] = 0;
        return;
    }

    while (src[i] && i + 1 < max) {
        dst[i] = src[i];
        i++;
    }

    dst[i] = 0;
}

static char *sh_next_token(char **p)
{
    char *s = *p;

    while (*s == ' ' || *s == '\t')
        s++;

    if (!*s) {
        *p = s;
        return 0;
    }

    char *start = s;

    while (*s && *s != ' ' && *s != '\t')
        s++;

    if (*s) {
        *s = 0;
        *p = s + 1;
    } else {
        *p = s;
    }

    return start;
}

static void script_env_clear(script_env_t *env)
{
    env->argc = 0;

    for (int i = 0; i <= SCRIPT_MAX_ARGS; i++)
        env->argv[i][0] = 0;
}

static void script_env_copy(script_env_t *dst, const script_env_t *src)
{
    dst->argc = src->argc;

    for (int i = 0; i <= SCRIPT_MAX_ARGS; i++)
        sh_copy(dst->argv[i], src->argv[i], SCRIPT_ARG_LEN);
}

static void script_substitute(const char *src, char *dst, uint32_t max)
{
    uint32_t n = 0;

    while (*src && n + 1 < max) {
        if (src[0] == '%' && src[1] == '%') {
            dst[n++] = '%';
            src += 2;
            continue;
        }

        if (src[0] == '%' && src[1] >= '0' && src[1] <= '9') {
            int idx = src[1] - '0';

            const char *a = (idx <= script_env.argc)
                ? script_env.argv[idx]
                : "";

            while (*a && n + 1 < max)
                dst[n++] = *a++;

            src += 2;
            continue;
        }

        dst[n++] = *src++;
    }

    dst[n] = 0;
}

void *memset(void *d, int c, size_t n)
{
    unsigned char *p = d;
    while (n--) *p++ = (unsigned char)c;
    return d;
}

void *memcpy(void *d, const void *s, size_t n)
{
    unsigned char *dd = d;
    const unsigned char *ss = s;
    while (n--) *dd++ = *ss++;
    return d;
}

static int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

static char *skip(char *s)
{
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')
        s++;
    return s;
}

static char *first_token(char *s)
{
    s = skip(s);

    char *p = s;
    while (*p && *p != ' ' && *p != '\t')
        p++;

    *p = 0;
    return s;
}

static int split_two(char *s, char **a, char **b)
{
    s = skip(s);
    *a = s;

    while (*s && *s != ' ' && *s != '\t')
        s++;

    if (!*s) {
        *b = s;
        return -1;
    }

    *s = 0;
    *b = skip(s + 1);

    return 0;
}

static uint32_t str_len(const char *s)
{
    uint32_t n = 0;

    if (!s)
        return 0;

    while (s[n])
        n++;

    return n;
}

static void reset_color(kapi_t *a)
{
    a->scr_color(COL_LGREY, COL_BLACK);
}

static void err(kapi_t *a, const char *fmt, const char *arg)
{
    a->scr_color(COL_LRED, COL_BLACK);
    a->printf(fmt, arg);
    reset_color(a);
}

static void help(kapi_t *a)
{
    a->scr_color(COL_YELLOW, COL_BLACK);
    a->printf("commands:\n");
    reset_color(a);

    a->printf("  help               this text\n");
    a->printf("  ls [path]          list directory\n");
    a->printf("  cat <path>         print file\n");
    a->printf("  echo <text>        print text\n");
    a->printf("  clear              clear screen\n");
    a->printf("  color              color palette\n");
    a->printf("  keys               key monitor (Esc exits)\n");
    a->printf("  selftest           disk write/readback test\n");
    a->printf("  edit [path]        open text editor\n");
    a->printf("  touch <path>       create empty file\n");
    a->printf("  mkdir <path>       create directory\n");
    a->printf("  rm <path>          delete file\n");
    a->printf("  rmdir <path>       delete empty directory\n");
    a->printf("  mv <from> <to>     rename/move\n");
    a->printf("  write <path> <txt> write text file\n");
    a->printf("  sync               flush superblock\n");
    a->printf("  reboot / poweroff / exit\n");

    a->scr_color(COL_DGREY, COL_BLACK);
    a->printf("line edit: Left Right Home End Backspace Delete, CapsLock\n");
    reset_color(a);
}

static void cmd_color(kapi_t *a)
{
    a->printf("fg: ");
    for (int i = 0; i < 16; i++) {
        a->scr_color((uint8_t)i, COL_BLACK);
        a->scr_puts("## ");
    }
    reset_color(a);
    a->printf("\nbg: ");

    for (int i = 0; i < 16; i++) {
        a->scr_color(COL_BLACK, (uint8_t)i);
        a->scr_puts("   ");
    }
    reset_color(a);
    a->printf("\n");
}

static void cmd_keys(kapi_t *a)
{
    a->printf("press keys, Esc to exit\n");

    for (;;) {
        int k = a->getc();

        if (k == KEY_ESC)
            break;

        if (k >= 0x100)
            a->printf("  0x%03x special\n", k);
        else if (k < 32)
            a->printf("  0x%02x control\n", k);
        else
            a->printf("  0x%02x '%c'\n", k, k);
    }
}

static int run_script_env(const char *path, const script_env_t *env);

static int shell_exec_line(char *line)
{
    char *p = line;

    while (*p == ' ' || *p == '\t')
        p++;

    if (!*p || *p == '#')
        return 0;

    char *cmd = p;

    while (*p && *p != ' ' && *p != '\t')
        p++;

    if (*p) {
        *p = 0;
        p++;
    }

    while (*p == ' ' || *p == '\t')
        p++;

    char *arg = p;

        if (strcmp(cmd, "help") == 0) {
            help(api);
        } else if (strcmp(cmd, "ls") == 0) {
            const char *p = arg[0] ? first_token(arg) : "/";
            if (api->fs_ls(p))
                err(api, "ls: cannot list '%s'\n", p);
        } else if (strcmp(cmd, "cat") == 0) {
            if (!arg[0])
                api->printf("usage: cat <path>\n");
            else {
                const char *p = first_token(arg);
                if (api->fs_cat(p))
                    err(api, "cat: cannot read '%s'\n", p);
            }
        } else if (strcmp(cmd, "echo") == 0) {
            api->printf("%s\n", arg);
        } else if (strcmp(cmd, "clear") == 0) {
            reset_color(api);
            api->scr_clear();
        } else if (strcmp(cmd, "color") == 0) {
            cmd_color(api);
        } else if (strcmp(cmd, "keys") == 0) {
            cmd_keys(api);
        } else if (strcmp(cmd, "selftest") == 0) {
            api->disk_selftest();
        } else if (strcmp(cmd, "reboot") == 0) {
            api->reboot();
        } else if (strcmp(cmd, "poweroff") == 0) {
            api->poweroff();
        } else if (strcmp(cmd, "exit") == 0) {
            return -2;  
        } else if (strcmp(cmd, "edit") == 0) {
            if (api->version < 3 || !api->exec) {
                api->scr_color(COL_LRED, COL_BLACK);
                api->printf("edit: requires kernel API v3\n");
                reset_color(api);
            } else {
                const char *path = arg[0] ? first_token(arg) : "/untitled.txt";

                if (api->exec("/apps/editor.bin", path) != 0) {
                    api->scr_color(COL_LRED, COL_BLACK);
                    api->printf("edit: failed to start editor\n");
                    reset_color(api);
                }
            }
        } else if (strcmp(cmd, "run") == 0) {
            if (!arg[0]) {
                api->printf("usage: run <path> [arg]\n");
            } else {
                char *prog = arg;
                char *rest = arg;

                while (*rest && *rest != ' ' && *rest != '\t')
                    rest++;

                if (*rest) {
                    *rest = 0;
                    rest = skip(rest + 1);
                } else {
                    rest = 0;
                }

                if (api->exec(prog, rest) != 0) {
                    api->scr_color(COL_LRED, COL_BLACK);
                    api->printf("run: failed to start %s\n", prog);
                    reset_color(api);
                }
            }
        } else if (strcmp(cmd, "touch") == 0) {
            if (api->version < 4 || !api->fs_create_file) {
                api->printf("unsupported\n");
            } else if (!arg[0]) {
                api->printf("usage: touch <path>\n");
            } else {
                const char *p = first_token(arg);
                if (api->fs_create_file(p))
                    api->printf("touch: failed\n");
            }

        } else if (strcmp(cmd, "mkdir") == 0) {
            if (api->version < 4 || !api->fs_mkdir) {
                api->printf("unsupported\n");
            } else if (!arg[0]) {
                api->printf("usage: mkdir <path>\n");
            } else {
                const char *p = first_token(arg);
                if (api->fs_mkdir(p))
                    api->printf("mkdir: failed\n");
            }

        } else if (strcmp(cmd, "rm") == 0) {
            if (api->version < 4 || !api->fs_unlink) {
                api->printf("unsupported\n");
            } else if (!arg[0]) {
                api->printf("usage: rm <path>\n");
            } else {
                const char *p = first_token(arg);
                if (api->fs_unlink(p))
                    api->printf("rm: failed\n");
            }

        } else if (strcmp(cmd, "rmdir") == 0) {
            if (api->version < 4 || !api->fs_rmdir) {
                api->printf("unsupported\n");
            } else if (!arg[0]) {
                api->printf("usage: rmdir <path>\n");
            } else {
                const char *p = first_token(arg);
                if (api->fs_rmdir(p))
                    api->printf("rmdir: failed\n");
            }

        } else if (strcmp(cmd, "mv") == 0) {
            if (api->version < 4 || !api->fs_rename) {
                api->printf("unsupported\n");
            } else {
                char *from, *to;

                if (split_two(arg, &from, &to) || !to[0]) {
                    api->printf("usage: mv <from> <to>\n");
                } else {
                    const char *t = first_token(to);

                    if (api->fs_rename(from, t))
                        api->printf("mv: failed\n");
                }
            }

        } else if (strcmp(cmd, "write") == 0) {
            if (api->version < 3 || !api->fs_write_file) {
                api->printf("unsupported\n");
            } else {
                char *path, *text;

                if (split_two(arg, &path, &text)) {
                    api->printf("usage: write <path> <text>\n");
                } else {
                    uint32_t len = str_len(text);

                    if (api->fs_write_file(path, text, len))
                        api->printf("write: failed\n");
                }
            }

        } else if (strcmp(cmd, "sync") == 0) {
            if (api->version < 4 || !api->fs_sync) {
                api->printf("unsupported\n");
            } else {
                if (api->fs_sync())
                    api->printf("sync failed\n");
                else
                    api->printf("sync ok\n");
            }
        } else if (strcmp(cmd, "memstat") == 0) {
            if (api->version >= 8 && api->memstat) {
                uint32_t u, f, m;
                api->memstat(&u, &f, &m);
                api->printf("heap: used=%u free=%u mapped=%u\n", u, f, m);
            } else {
                api->printf("memstat: requires API v8\n");
            }
        } else if (strcmp(cmd, "kapistat") == 0) {
            api->printf("alloc=%p free=%p realloc=%p fs_size=%p\n",
                        api->alloc,
                        api->free,
                        api->realloc,
                        api->fs_filesize);
        } else if (strcmp(cmd, "alloc4") == 0) {
            if (api->version >= 8 && api->alloc) {
                void *p = api->alloc(4 * 1024 * 1024);
                api->printf("alloc4=%p\n", p);
                if (p && api->free)
                    api->free(p);
            } else {
                api->printf("alloc4: no api->alloc\n");
            }

        } else if (strcmp(cmd, "alloc16") == 0) {
            if (api->version >= 8 && api->alloc) {
                void *p = api->alloc(16 * 1024 * 1024);
                api->printf("alloc16=%p\n", p);
                if (p && api->free)
                    api->free(p);
            } else {
                api->printf("alloc16: no api->alloc\n");
            }
        } else if (strcmp(cmd, "drvload") == 0) {
        if (api->version >= 10 && api->drv_load) {
                char *p = first_token(arg);
                if (!*p)
                    api->printf("usage: drvload <path>\n");
                else if (api->drv_load(p))
                    api->printf("drvload: failed\n");
            } else {
                api->printf("drvload: requires API v10\n");
            }
        } else if (strcmp(cmd, "drvlist") == 0) {
            if (api->version >= 10 && api->drv_list)
                api->drv_list();
        } else if (strcmp(cmd, "script") == 0 || strcmp(cmd, "sh") == 0) {
            char tmp[256];
            sh_copy(tmp, arg, sizeof(tmp));

            char *p = tmp;
            char *path = sh_next_token(&p);

            if (!path) {
                api->printf("usage: script <path> [args...]\n");
                return -1;
            }

            script_env_t env;
            script_env_clear(&env);

            sh_copy(env.argv[0], path, SCRIPT_ARG_LEN);

            while (env.argc < SCRIPT_MAX_ARGS) {
                char *t = sh_next_token(&p);

                if (!t)
                    break;

                sh_copy(env.argv[env.argc + 1], t, SCRIPT_ARG_LEN);
                env.argc++;
        }

        return run_script_env(env.argv[0], &env);
    
        } else {
            err(api, "unknown command: %s\n", cmd);
        }

    return 0;
}

static int run_script_env(const char *path, const script_env_t *env)
{
    if (script_depth >= SCRIPT_MAX_DEPTH) {
        api->printf("script: too deep\n");
        return -1;
    }

    char *buf = 0;
    int allocated = 0;

    if (api->version >= 8 && api->alloc) {
        buf = (char *)api->alloc(SCRIPT_BUF_SIZE);
        allocated = 1;
    } else if (script_depth == 0) {
        buf = script_static_buf;
    }

    if (!buf) {
        api->printf("script: no memory for script buffer\n");
        return -1;
    }

    uint32_t len = 0;

    if (api->fs_read(path, buf, SCRIPT_BUF_SIZE - 1, &len) != 0) {
        api->printf("script: cannot read %s\n", path);

        if (allocated && api->free)
            api->free(buf);

        return -1;
    }

    buf[len] = 0;

    script_env_t old_env;
    script_env_copy(&old_env, &script_env);
    script_env_copy(&script_env, env);

    script_depth++;

    char *p = buf;
    int rc = 0;

    while (*p) {
        char *start = p;

        while (*p && *p != '\n')
            p++;

        char *end = p;

        if (*p == '\n')
            p++;

        while (end > start &&
               (end[-1] == '\r' ||
                end[-1] == ' '  ||
                end[-1] == '\t'))
            end--;

        *end = 0;

        char *s = start;

        while (*s == ' ' || *s == '\t')
            s++;

        if (!*s || *s == '#')
            continue;

        int ignore_error = 0;

        if (*s == '-') {
            ignore_error = 1;
            s++;

            while (*s == ' ' || *s == '\t')
                s++;
        }

        char line[SCRIPT_LINE_SIZE];
        script_substitute(s, line, sizeof(line));

        rc = shell_exec_line(line);

        if (ignore_error)
            rc = 0;

        if (rc != 0)
            break;
    }

    script_depth--;
    script_env_copy(&script_env, &old_env);

    if (allocated && api->free)
        api->free(buf);

    return rc;
}

PROGRAM_ENTRY void prog_main(kapi_t *a)
{
    api = a;

    if (!api)
        return;

    api->scr_color(COL_LCYAN, COL_BLACK);
    api->printf("\nKerOS shell (api v%u)\n", api->version);
    reset_color(api);
    api->printf("type 'help'\n");

    char line[256];

    /* Автозапуск скрипта при старте шелла */
    if (api->version >= 9 && api->fs_filesize) {
        uint32_t sz;

        if (api->fs_filesize("/system/startup.shl", &sz) == 0) {
            script_env_t env;
            script_env_clear(&env);
            sh_copy(env.argv[0], "/system/startup.shl", SCRIPT_ARG_LEN);
            run_script_env(env.argv[0], &env);
        }
    }

    for (;;) {
        api->printf("sh> ");

        if (api->getline(line, sizeof(line)) < 0)
            break;

        if (!line[0])
            continue;

        int rc = shell_exec_line(line);

        if (rc == -2)
            break;
    }
}