#include <stddef.h>
#include <stdint.h>
#include <kernel/kapi.h>
#include <kernel/colors.h>
#include <kernel/keys.h>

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

static char *trim(char *s)
{
    s = skip(s);

    char *end = s;
    while (*end) end++;

    while (end > s &&
           (end[-1] == ' ' || end[-1] == '\t' ||
            end[-1] == '\r' || end[-1] == '\n'))
        end--;

    *end = 0;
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

static void split(char *line, char **cmd, char **arg)
{
    line = trim(line);
    *cmd = line;

    while (*line && *line != ' ' && *line != '\t')
        line++;

    if (*line) {
        *line = 0;
        line = skip(line + 1);
    }

    *arg = line;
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

PROGRAM_ENTRY void prog_main(kapi_t *api)
{
    if (!api)
        return;

    if (!api->printf)
        return;

    if (api->version < 2 ||
        !api->scr_color ||
        !api->scr_clear ||
        !api->getline) {
        api->printf("shell: invalid kernel API (version=%u)\n",
                    api->version);
        return;
    }

    char line[128];

    if (api->version < 2) {
        api->printf("shell: kernel API too old (need v2)\n");
        return;
    }

    api->scr_color(COL_LCYAN, COL_BLACK);
    api->printf("\nKerOS shell (api v%u)\n", api->version);
    reset_color(api);
    api->printf("type 'help'\n");

    for (;;) {
        api->scr_color(COL_LGREEN, COL_BLACK);
        api->printf("sh> ");
        reset_color(api);

        int len = api->getline(line, sizeof(line));
        if (len < 0)
            break;

        if (!line[0])
            continue;

        char *cmd, *arg;
        split(line, &cmd, &arg);

        if (!cmd[0])
            continue;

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
            break;
        } else if (strcmp(cmd, "edit") == 0) {
            if (api->version < 3 || !api->exec) {
                api->scr_color(COL_LRED, COL_BLACK);
                api->printf("edit: requires kernel API v3\n");
                reset_color(api);
            } else {
                const char *path = arg[0] ? first_token(arg) : "/untitled.txt";

                if (api->exec("/bin/editor.bin", path) != 0) {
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
        } else {
            err(api, "unknown command: %s\n", cmd);
        }
    }

    reset_color(api);
}