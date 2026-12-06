#define _POSIX_C_SOURCE 200809L
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define MAX_TOKENS 256
#define MAX_JOBS 128

typedef struct { char *v[MAX_TOKENS]; int n; } Tokens;
typedef struct { pid_t pid; int active; } Job;
static Job jobs[MAX_JOBS];
static int last_status = 0;

/* ---------- tokenizer: whitespace, quotes, escapes and shell operators ---------- */
static int is_operator_char(char c) {
    return c == '|' || c == '<' || c == '>' || c == '&' || c == ';';
}
static void push_token(Tokens *t, char *s) {
    if (t->n >= MAX_TOKENS - 1) { fprintf(stderr, "mini-sh: trop de tokens\n"); free(s); return; }
    t->v[t->n++] = s;
}
static int tokenize(const char *line, Tokens *t) {
    size_t i = 0, len = strlen(line);
    memset(t, 0, sizeof(*t));
    while (i < len) {
        while (isspace((unsigned char)line[i])) i++;
        if (!line[i]) break;
        if (line[i] == '#') break;
        if (line[i] == '|' || line[i] == '<' || line[i] == '>' || line[i] == '&' || line[i] == ';') {
            size_t n = 1;
            if ((line[i] == '>' && line[i+1] == '>') ||
                (line[i] == '&' && line[i+1] == '&') ||
                (line[i] == '|' && line[i+1] == '|')) n = 2;
            push_token(t, strndup(line+i, n)); i += n; continue;
        }
        char *word = calloc(len + 1, 1);
        if (!word) return -1;
        size_t w = 0; char quote = 0;
        while (i < len) {
            char c = line[i];
            if (quote) {
                if (c == quote) { quote = 0; i++; }
                else if (c == '\\' && quote == '"' && i+1 < len) { i++; word[w++] = line[i++]; }
                else { word[w++] = c; i++; }
            } else {
                if (c == '\'' || c == '"') { quote = c; i++; }
                else if (c == '\\' && i+1 < len) { i++; word[w++] = line[i++]; }
                else if (isspace((unsigned char)c) || is_operator_char(c)) break;
                else { word[w++] = c; i++; }
            }
        }
        if (quote) { fprintf(stderr, "mini-sh: guillemet non fermé\n"); free(word); return -1; }
        if (w == 0) { free(word); continue; }
        push_token(t, word);
    }
    t->v[t->n] = NULL;
    return 0;
}

static char *expand_variables(const char *input) {
    size_t cap = strlen(input) + 64, used = 0;
    char *out = malloc(cap);
    if (!out) return NULL;
    for (size_t i=0; input[i];) {
        if (input[i] == '$') {
            if (input[i+1] == '?') {
                char num[32]; snprintf(num, sizeof num, "%d", last_status);
                size_t n=strlen(num);
                while (used+n+1>cap) { cap*=2; out=realloc(out,cap); if(!out)return NULL; }
                memcpy(out+used,num,n); used+=n; i+=2; continue;
            }
            size_t j=i+1, start=j;
            if (input[j]=='{') { start=++j; while(input[j] && input[j]!='}') j++;
                if(input[j]=='}') {
                    char *name=strndup(input+start,j-start); const char *val=getenv(name); free(name);
                    if(val) { size_t n=strlen(val); while(used+n+1>cap){cap*=2;out=realloc(out,cap);if(!out)return NULL;} memcpy(out+used,val,n);used+=n; }
                    i=j+1; continue;
                }
            } else if (isalpha((unsigned char)input[j]) || input[j]=='_') {
                while(isalnum((unsigned char)input[j]) || input[j]=='_') j++;
                char *name=strndup(input+start,j-start); const char *val=getenv(name); free(name);
                if(val) { size_t n=strlen(val); while(used+n+1>cap){cap*=2;out=realloc(out,cap);if(!out)return NULL;} memcpy(out+used,val,n);used+=n; }
                i=j; continue;
            }
        }
        if (used+2>cap) { cap*=2; out=realloc(out,cap); if(!out)return NULL; }
        out[used++]=input[i++];
    }
    out[used]=0; return out;
}
static void expand_tokens(Tokens *t) {
    for(int i=0;i<t->n;i++) if(strchr(t->v[i], '$')) {
        char *expanded=expand_variables(t->v[i]);
        if(expanded) { free(t->v[i]); t->v[i]=expanded; }
    }
}
static void free_tokens(Tokens *t) { for (int i=0;i<t->n;i++) free(t->v[i]); t->n=0; }

/* ---------- background process bookkeeping ---------- */
static void reap_jobs(void) {
    int status; pid_t p;
    while ((p = waitpid(-1, &status, WNOHANG)) > 0) {
        for (int i=0;i<MAX_JOBS;i++) if (jobs[i].active && jobs[i].pid == p) {
            fprintf(stderr, "[%ld] terminé (status %d)\n", (long)p, WIFEXITED(status)?WEXITSTATUS(status):128);
            jobs[i].active=0; break;
        }
    }
}
static void add_job(pid_t p) {
    for (int i=0;i<MAX_JOBS;i++) if (!jobs[i].active) { jobs[i].pid=p; jobs[i].active=1; return; }
    fprintf(stderr, "mini-sh: table des jobs pleine\n");
}

/* ---------- built-ins ---------- */
static int builtin_index(const char *s) {
    if (!s) return 0;
    if (!strcmp(s,"cd")) return 1;
    if (!strcmp(s,"pwd")) return 2;
    if (!strcmp(s,"exit")) return 3;
    if (!strcmp(s,"export")) return 4;
    return 0;
}
static int run_builtin(char **argv) {
    if (!argv[0]) return 0;
    if (!strcmp(argv[0],"cd")) {
        const char *dest = argv[1] ? argv[1] : getenv("HOME");
        if (!dest) { fprintf(stderr,"cd: HOME non défini\n"); return 1; }
        if (chdir(dest) < 0) { perror("cd"); return 1; }
        return 0;
    }
    if (!strcmp(argv[0],"pwd")) {
        char *cwd = getcwd(NULL,0);
        if (!cwd) { perror("pwd"); return 1; }
        puts(cwd); free(cwd); return 0;
    }
    if (!strcmp(argv[0],"export")) {
        if (!argv[1]) {
            extern char **environ;
            for (char **e=environ; *e; e++) puts(*e);
            return 0;
        }
        char *eq = strchr(argv[1], '=');
        if (!eq) { fprintf(stderr,"export: usage: export NOM=valeur\n"); return 1; }
        *eq = '\0';
        if (!argv[1][0] || setenv(argv[1], eq+1, 1) < 0) { perror("export"); *eq='='; return 1; }
        *eq = '=';
        return 0;
    }
    if (!strcmp(argv[0],"exit")) {
        int code = argv[1] ? atoi(argv[1]) : last_status;
        exit(code & 255);
    }
    return 0;
}

/* ---------- redirections ---------- */
static int apply_redirections(char **argv, int *argc) {
    int out=0;
    for (int i=0; i<*argc;) {
        int target=-1, flags=0;
        if (!strcmp(argv[i],"<")) { target=STDIN_FILENO; flags=O_RDONLY; }
        else if (!strcmp(argv[i],">")) { target=STDOUT_FILENO; flags=O_WRONLY|O_CREAT|O_TRUNC; }
        else if (!strcmp(argv[i],">>")) { target=STDOUT_FILENO; flags=O_WRONLY|O_CREAT|O_APPEND; }
        if (target < 0) { i++; continue; }
        if (i+1 >= *argc) { fprintf(stderr,"mini-sh: fichier manquant après %s\n",argv[i]); return -1; }
        int fd=open(argv[i+1],flags,0644);
        if (fd<0) { perror(argv[i+1]); return -1; }
        if (dup2(fd,target)<0) { perror("dup2"); close(fd); return -1; }
        close(fd);
        for (int j=i;j+2<=*argc;j++) argv[j]=argv[j+2];
        *argc-=2;
    }
    argv[*argc]=NULL; return out;
}

/* ---------- command execution ---------- */
static int run_command(char **argv, int background, int in_child) {
    int argc=0; while (argv[argc]) argc++;
    if (!argc) return 0;
    /* Parent-only builtins must run in parent for cd/export/exit. */
    if (!in_child && !background && builtin_index(argv[0])) {
        int saved_in=dup(STDIN_FILENO), saved_out=dup(STDOUT_FILENO);
        char **copy=calloc((size_t)argc+1,sizeof(char *));
        if(!copy) return 1;
        for(int i=0;i<argc;i++) copy[i]=argv[i];
        int rc=apply_redirections(copy,&argc);
        if (rc==0 && argc) rc=run_builtin(copy);
        free(copy);
        if (saved_in>=0) { dup2(saved_in,STDIN_FILENO); close(saved_in); }
        if (saved_out>=0) { dup2(saved_out,STDOUT_FILENO); close(saved_out); }
        return rc;
    }
    pid_t pid=fork();
    if (pid<0) { perror("fork"); return 1; }
    if (pid==0) {
        signal(SIGINT,SIG_DFL);
        signal(SIGQUIT,SIG_DFL);
        if (apply_redirections(argv,&argc)<0) _exit(1);
        if (!argc) _exit(0);
        if (builtin_index(argv[0])) _exit(run_builtin(argv));
        execvp(argv[0],argv);
        fprintf(stderr,"mini-sh: %s: %s\n",argv[0],strerror(errno));
        _exit(errno==ENOENT?127:126);
    }
    if (background) { add_job(pid); printf("[%ld] lancé en arrière-plan\n",(long)pid); return 0; }
    int status;
    while (waitpid(pid,&status,0)<0) { if(errno==EINTR) continue; perror("waitpid"); return 1; }
    return WIFEXITED(status)?WEXITSTATUS(status):(WIFSIGNALED(status)?128+WTERMSIG(status):1);
}
static int run_pipeline(char ***commands, int count, int background) {
    if (count==1) return run_command(commands[0],background,0);
    int prev=-1, fds[2], status=0; pid_t pids[64];
    if (count>64) { fprintf(stderr,"mini-sh: pipeline trop long\n"); return 2; }
    for (int i=0;i<count;i++) {
        if (i<count-1 && pipe(fds)<0) { perror("pipe"); return 1; }
        pid_t p=fork();
        if (p<0) { perror("fork"); return 1; }
        if (p==0) {
            signal(SIGINT,SIG_DFL);
            if (prev!=-1) { dup2(prev,STDIN_FILENO); close(prev); }
            if (i<count-1) { close(fds[0]); dup2(fds[1],STDOUT_FILENO); close(fds[1]); }
            int argc=0; while(commands[i][argc]) argc++;
            if (apply_redirections(commands[i],&argc)<0) _exit(1);
            if (!argc) _exit(0);
            if (builtin_index(commands[i][0])) _exit(run_builtin(commands[i]));
            execvp(commands[i][0],commands[i]);
            fprintf(stderr,"mini-sh: %s: %s\n",commands[i][0],strerror(errno)); _exit(127);
        }
        pids[i]=p;
        if (prev!=-1) close(prev);
        if (i<count-1) { close(fds[1]); prev=fds[0]; }
    }
    if (background) { for(int i=0;i<count;i++) add_job(pids[i]); puts("[pipeline] lancé en arrière-plan"); return 0; }
    for(int i=0;i<count;i++) {
        int st; while(waitpid(pids[i],&st,0)<0) { if(errno==EINTR) continue; perror("waitpid"); break; }
        if(i==count-1) status=WIFEXITED(st)?WEXITSTATUS(st):(WIFSIGNALED(st)?128+WTERMSIG(st):1);
    }
    return status;
}

/* ---------- parser for ;, &&, ||, | and trailing & ---------- */
static int execute_line(Tokens *t) {
    if (!t->n) return 0;
    int overall=0, start=0, run_next=1;
    while (start<t->n) {
        int end=start;
        while(end<t->n && strcmp(t->v[end],";") && strcmp(t->v[end],"&&") && strcmp(t->v[end],"||")) end++;
        if (run_next) {
            int background=0;
            if (end>start && !strcmp(t->v[end-1],"&")) { background=1; end--; }
            char **cmds[64]; int ncmd=0, cstart=start;
            for(int i=start;i<=end;i++) if(i==end || !strcmp(t->v[i],"|")) {
                if(ncmd>=64) { fprintf(stderr,"mini-sh: trop de commandes dans le pipeline\n"); return 2; }
                cmds[ncmd]=calloc((size_t)(i-cstart+1),sizeof(char*));
                int k=0; for(int j=cstart;j<i;j++) cmds[ncmd][k++]=t->v[j];
                cmds[ncmd][k]=NULL; ncmd++; cstart=i+1;
            }
            overall=run_pipeline(cmds,ncmd,background);
            for(int i=0;i<ncmd;i++) free(cmds[i]);
        }
        if (end<t->n && !strcmp(t->v[end],"&&")) run_next=(overall==0);
        else if (end<t->n && !strcmp(t->v[end],"||")) run_next=(overall!=0);
        else run_next=1;
        start=end+1;
    }
    return overall;
}

int main(void) {
    char *line=NULL; size_t cap=0;
    signal(SIGINT,SIG_IGN); /* parent ignores Ctrl+C; children restore default */
    signal(SIGQUIT,SIG_IGN);
    puts("Mini Shell C — tapez 'help' pour les commandes intégrées.");
    while (1) {
        reap_jobs();
        char *cwd=getcwd(NULL,0);
        printf("%s $ ",cwd?cwd:"mini-sh"); free(cwd); fflush(stdout);
        ssize_t n=getline(&line,&cap,stdin);
        if(n<0) { putchar('\n'); break; }
        if(n && line[n-1]=='\n') line[n-1]='\0';
        if(!strcmp(line,"help")) {
            puts("Commandes: cd [dir], pwd, export NOM=valeur, exit [code]");
            puts("Syntaxe: commande [args], < fichier, > fichier, >> fichier, cmd | cmd");
            puts("          cmd ; cmd, cmd && cmd, cmd || cmd, cmd &");
            puts("Quotes simples/doubles prises en charge. Historique readline non inclus.");
            continue;
        }
        Tokens t;
        if(tokenize(line,&t)==0) { expand_tokens(&t); last_status=execute_line(&t); }
        free_tokens(&t);
    }
    free(line);
    return last_status;
}
