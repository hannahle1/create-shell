#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <fcntl.h>
#include <signal.h>
#include <errno.h>
#include <sys/types.h>
#include <sys/wait.h>

#define MAX_INPUT 4096
#define MAX_ARGS 64
#define MAX_CMDS 64

// Lưu danh sách PID của các tiến trình con đang chạy để xử lý Ctrl+C và Ctrl+\

static pid_t active_pids[MAX_CMDS];
static int active_pid_count = 0;
static volatile sig_atomic_t prompt_interrupted = 0;

static void set_active_pids(const pid_t *pids, int count) {
    active_pid_count = 0;
    for (int i = 0; i < count && i < MAX_CMDS; i++) {
        if (pids[i] > 0) {
            active_pids[active_pid_count++] = pids[i];
        }
    }
}

static void clear_active_pids(void) {
    active_pid_count = 0;
}

// Xử lý Ctrl+C (SIGINT):
// - Nếu đang có tiến trình con chạy: chuyển tín hiệu cho các tiến trình con, giữ shell sống
// - Nếu đang chờ nhập lệnh: đánh dấu ngắt dòng nhập và in lại dấu nhắc ở vòng lặp chính
static void handle_sigint(int sig) {
    (void)sig;
    if (active_pid_count > 0) {
        for (int i = 0; i < active_pid_count; i++) {
            if (active_pids[i] > 0) {
                kill(active_pids[i], SIGINT);
            }
        }
    } else {
        prompt_interrupted = 1;
    }
}

// Xử lý Ctrl+\ (SIGQUIT): kết thúc ngay cả lệnh đang chạy (nếu có) lẫn shell it007sh
static void handle_sigquit(int sig) {
    (void)sig;
    for (int i = 0; i < active_pid_count; i++) {
        if (active_pids[i] > 0) {
            kill(active_pids[i], SIGKILL);
        }
    }
    _exit(0);
}

static void setup_shell_signals(void) {
    struct sigaction sa_int;
    //xóa sạch rác bộ nhớ trong struct trước khi điền thông tin
    memset(&sa_int, 0, sizeof(sa_int));
    //chỉ định hàm sẽ chạy khi tín hiệu ập tới
    sa_int.sa_handler = handle_sigint;
    //làm rỗng mặt nạ tín hiệu chặn thêm 
    //— nghĩa là trong lúc đang chạy handler này, không chặn thêm tín hiệu đặc biệt nào khác ngoài quy tắc mặc định.
    sigemptyset(&sa_int.sa_mask);
    // Không đặt SA_RESTART
    // Khi người dùng bấm Ctrl+C, lúc shell đang chờ ở fgets() hoặc waitpid(), lời gọi hệ thống sẽ bị ngắt (EINTR) để phản hồi ngay thay vì tự khởi động lại và chờ tiếp.
    sa_int.sa_flags = 0; 
    //đăng kí chính thức với hệ điều hành
    sigaction(SIGINT, &sa_int, NULL);

    struct sigaction sa_quit;
    memset(&sa_quit, 0, sizeof(sa_quit));
    sa_quit.sa_handler = handle_sigquit;
    sigemptyset(&sa_quit.sa_mask);
    sa_quit.sa_flags = 0;
    sigaction(SIGQUIT, &sa_quit, NULL);
}

//Tra tín hiệu về mặc định cho tiến trình con 
//vì khi fork() tách ra tiến trình con, tiến trình con thừa hưởng cách xử lý tín hiệu từ shell cha
static void restore_child_signals(void) {
    signal(SIGINT, SIG_DFL); //SIG_DFL: signal default
    signal(SIGQUIT, SIG_DFL);
}

//*
// Tìm cặp backquote trong cùng (`...`) không chứa backquote bên trong -> lệnh cần chạy
// Trả về 1 nếu tìm thấy (ghi vị trí mở/đóng qua out_open, out_close), 0 nếu không còn backquote
// '...': phải giữ nguyên văn từng ký tự, không thực thi lệnh
static int find_innermost_backtick(const char *s, int *out_open, int *out_close) {
    int last_open = -1;
    int in_single = 0;

    for (int i = 0; s[i] != '\0'; i++) { //'\0': kí tự null kết thúc chuỗi
        if (s[i] == '\'' && last_open == -1) { //nếu viết ''': c tưởng ' thứ 2 là đóng
            in_single = !in_single;
            continue;
        }

        if (in_single && last_open == -1) {
            continue;
        }

        // Đếm số dấu '\' đứng ngay trước ký tự hiện tại
        // thoát (escape): tạm thời tắt ý nghĩa đặc biệt của một kí tự để biến no thành kí tự chữ bình thường
        int backslashes = 0;
        for (int k = i - 1; k >= 0 && s[k] == '\\'; k--) {
            backslashes++;
        }

        //vd: echo `echo a` `echo b`
        //*out_open = 5, *out_close = 12 -> trả về cặp backquote đầu tiên tìm được từ trái sang phải
        if (s[i] == '`' && (backslashes % 2 == 0)) {
            if (last_open != -1) {
                *out_open = last_open;
                *out_close = i;
                return 1;
            }
            last_open = i;
        }
    }
    return 0;
}

// Chuẩn hóa chuỗi đầu ra của lệnh trong backquote: thay '\n' thành ' ' và bỏ khoảng trắng thừa đầu/cuối
// Đổi \n hoặc \r thành dấu cách → cắt khoảng trắng thừa ở đuôi bằng '\0' 
//→ dùng memmove dồn phần ruột bỏ khoảng trắng đầu về đầu chuỗi.
static void normalize_backtick_output(char *str) {
    for (char *p = str; *p != '\0'; p++) {
        if (*p == '\n' || *p == '\r') {
            *p = ' ';
        }
    }
    size_t len = strlen(str);
    while (len > 0 && (str[len - 1] == ' ' || str[len - 1] == '\t')) {
        str[--len] = '\0';
    }
    size_t start = 0;
    while (str[start] == ' ' || str[start] == '\t') {
        start++;
    }
    if (start > 0) {
        memmove(str, str + start, strlen(str + start) + 1);
    }
}

// Thực thi một lệnh con bên trong backquote và thu kết quả stdout vào bộ nhớ (không tạo file tạm)
// chạy lệnh con subcmd (bên trong backquote) ở một tiến trình con, chuyển hướng đầu ra chuẩn (stdout) của nó qua pipe để shell cha đọc về và làm sạch bằng normalize_backtick_output.
// pipe + fork + dup2(..., STDOUT_FILENO) để bắt stdout của sh -c → cha đóng pfd[1] 
// rồi read từ pfd[0] (xử lý EINTR) → waitpid thu dọn con → normalize_backtick_output làm sạch chuỗi.
static int run_subcommand_capture(const char *subcmd, char *out_buf, size_t out_cap) {
    int pfd[2];
    //pfd[0]: read
    //pfd[1]: write
    if (pipe(pfd) < 0) {
        return -1;
    }

    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        return -1;
    }

    if (pid == 0) {
        restore_child_signals();
        close(pfd[0]);
        if (dup2(pfd[1], STDOUT_FILENO) < 0) {
            close(pfd[1]);
            _exit(1);
        }
        close(pfd[1]);
        //'sh': tên chương trình (argv[0]), '-c' báo cho sh biết 'hãy đọc và chạy lệnh lấy từ đối số tiếp theo'
        char *sh_argv[] = {"sh", "-c", (char *)subcmd, NULL};
        //tìm chương trình 'sh' và ghi đè toàn bộ tiến trình con hiện tại bằng chương trình sh mới
        execvp("sh", sh_argv); 
        _exit(127);
        //dùng _exit chứ không phải exit để không flush trùng buffer của cha
        //dùng sh -c vì: lệnh bên trong backquote có thể chứa pipe (|), chuyển hướng (>),
        //nhờ giao cho sh -c, sh tự phân tích và thực thi chuỗi lệnh đó rồi đẩy kết quả ra stdout (đã nối vào pipe) để tiến trình cha đọc lại
    
    }
    //Đóng pfd[1] ngay khi thoát con thì đầu đọc pfd[0] mới nhận được EOF (End-of-File) và không bị treo vĩnh viễn
    close(pfd[1]);
    pid_t one[1] = {pid};
    //đăng kí PID con để quản lí tín hiệu nếu cần
    set_active_pids(one, 1);

    size_t used = 0;
    out_buf[0] = '\0';
    //vòng lặp đọc dữ liệu vào out_buf cho tới khi đầy buffer hoặc gặp EOF
    while (used + 1 < out_cap) {
        ssize_t n = read(pfd[0], out_buf + used, out_cap - 1 - used);
        if (n > 0) {
            used += (size_t)n;
            out_buf[used] = '\0';
        //EINTR: Interrupted system call occurs when a blocking (waiting) system call is interrupted by a signal before it completes
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            break;
        }
    }
    close(pfd[0]);

    int status = 0;
    //waitpid (lặp lại nếu gặp EINTR) thu dọn con tránh tiến trình zombie
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    clear_active_pids();
    //làm sạch chuỗi
    normalize_backtick_output(out_buf);
    return 0;
}

// Mở rộng tất cả backquotes (`...`), bao gồm trường hợp lồng nhau từ trong ra ngoài
/*Vòng lặp liên tục tìm cặp backquote trong cùng → cắt lệnh bên trong → gỡ escape \`, \", \\
→ chạy bằng run_subcommand_capture → ghép prefix + sub_out + suffix đè lại vào line (có kiểm tra giới hạn cap) cho đến khi không còn cặp nào.
*/
//* run ex
static int expand_backquotes(char *line, size_t cap) {
    while (1) {
        int open_idx = -1, close_idx = -1;
        if (!find_innermost_backtick(line, &open_idx, &close_idx)) {
            break;
        }

        int inner_len = close_idx - open_idx - 1;
        if (inner_len < 0 || inner_len >= MAX_INPUT) {
            return -1;
        }

        //Tách phần lệnh bên trong
        //trỏ ngay vào ký tự đầu tiên sau dấu ` mở
        char inner_cmd[MAX_INPUT];
        //inner_len: số lượng ký tự nằm giữa dấu mở và dấu đóng
        //memcpy(...): sao chép đúng inner_len ký tự đó sang mảng mới inner_cmd
        memcpy(inner_cmd, line + open_idx + 1, (size_t)inner_len);
        inner_cmd[inner_len] = '\0';

        // Gỡ escape \" hoặc \` bên trong lệnh con nếu có
        /* Nếu gặp \ theo sau là `, " hoặc \ thì lấy luôn kí tự đứng sau
        VD:
        \" thành " 
        \\ thành \
        \b thành \b
        VD:
        echo `echo \"hi\" \\`
        -> hi \
        */
        //duyệt qua inner_cmd và bóc bớt 1 dấu \ đứng ngay trước `, " hoặc \ để tạo thành cleaned_cmd (còn \ trước các ký tự khác thì giữ nguyên) trước khi đem chạy lệnh con.
        char cleaned_cmd[MAX_INPUT];
        int ci = 0;
        for (int j = 0; inner_cmd[j] != '\0' && ci + 1 < MAX_INPUT; j++) {
            if (inner_cmd[j] == '\\' && (inner_cmd[j + 1] == '`' || inner_cmd[j + 1] == '"' || inner_cmd[j + 1] == '\\')) {
                cleaned_cmd[ci++] = inner_cmd[++j];
            } else {
                cleaned_cmd[ci++] = inner_cmd[j];
            }
        }
        cleaned_cmd[ci] = '\0';

        //chạy lệnh con và lấy kết quả
        char sub_out[MAX_INPUT];
        if (run_subcommand_capture(cleaned_cmd, sub_out, sizeof(sub_out)) < 0) {
            return -1;
        }

        size_t prefix_len = (size_t)open_idx;
        size_t out_len = strlen(sub_out);
        const char *suffix = line + close_idx + 1;
        size_t suffix_len = strlen(suffix);

        //Tính độ dài sau khi thay thế: nếu vượt cap thì trả về -1
        if (prefix_len + out_len + suffix_len + 1 > cap) {
            return -1;
        }

        //ghép 3 phần lại vào next_line, rồi copy ngược vào line
        char next_line[MAX_INPUT];
        memcpy(next_line, line, prefix_len);
        memcpy(next_line + prefix_len, sub_out, out_len);
        memcpy(next_line + prefix_len + out_len, suffix, suffix_len + 1);
        strcpy(line, next_line);
    }
    return 0;
}

// Function to take input from the user
int takeInput(char *input) {
    while (1) {
        prompt_interrupted = 0;

        // Prompt
        printf("it007sh> ");
        fflush(stdout);

        // Get input from keyboard
        if (fgets(input, MAX_INPUT, stdin) == NULL) {
            if (prompt_interrupted || errno == EINTR) {
                clearerr(stdin);
                printf("\n");
                continue;
            }
            // If input fails (e.g., Ctrl+D), exit shell
            return -1;
        }

        // Trim newline: so command names and arguments do not contain \n
        /*size_t strcspn(const char *__s, const char *__reject)
        Return the length of the initial segment of S which
        consists entirely of characters not in REJECT.*/
        input[strcspn(input, "\r\n")] = 0;
        return 0;
    }
}

// Tách câu lệnh theo '|' thành mảng nhiều lệnh con (hỗ trợ >= 2 lệnh),
// bỏ qua '|' nằm trong '...' / "..." / `...`
int parsePipeMulti(char *input, char *cmds[]) {
    int count = 0;
    int in_single = 0;
    int in_double = 0;
    int in_backtick = 0;

    while (*input == ' ' || *input == '\t') input++;
    char *cmdStart = input;

    for (char *p = input; *p != '\0'; p++) {
        if (*p == '\\' && !in_single && p[1] != '\0') {
            p++;
            continue;
        }
        if (*p == '\'' && !in_double && !in_backtick) {
            in_single = !in_single;
        } else if (*p == '"' && !in_single && !in_backtick) {
            in_double = !in_double;
        } else if (*p == '`' && !in_single && !in_double) {
            in_backtick = !in_backtick;
        //Gặp | hợp lệ (không nằm trong '', "", ``)
        } else if (*p == '|' && !in_single && !in_double && !in_backtick) {
            //Kiểm tra tràn mảng
            if (count >= MAX_CMDS - 1) return -1;
            //Kết thúc chuỗi cho lệnh hiện tại ngay vị trí |
            *p = '\0';
            cmds[count++] = cmdStart;

            //Nhích p++ sang kí tự sau |
            p++;
            //bỏ qua khoảng trắng/tab đầu lệnh kế tiếp
            while (*p == ' ' || *p == '\t') p++;
            cmdStart = p;
            //Nếu gõ ls | (bị thiếu lệnh sau pipe)
            if (*p == '\0') return -1;
            //Vì vòng for sẽ tự p++ ở bước lặp tiếp theo
            p--;
        }
    }
    //Duyệt hết chuỗi
    if (count >= MAX_CMDS) return -1;
    //gán lệnh cuối cùng
    cmds[count++] = cmdStart;
    return count;
}

//*
// Bỏ dấu nháy đơn / nháy kép bao quanh token nếu có (vd: "data" -> data)
static void strip_outer_quotes(char *tok) {
    size_t len = strlen(tok);
    if (len >= 2 && ((tok[0] == '"' && tok[len - 1] == '"') ||
                     (tok[0] == '\'' && tok[len - 1] == '\''))) {
        tok[len - 1] = '\0';
        memmove(tok, tok + 1, len - 1);
    }
}

// Function to split a command stage into command + arguments and extract '<' / '>' files
// find the delimiter that exists between the words in a string
// split the string up into those individual words
// first strtok: return a pointer to the first token and insert NULL after it
// call strtok repeatedly with NULL because we're tokenizing the same string
int parseStageAndRedirect(char *stage, char **args, char **infile, char **outfile) {
    int argc = 0;
    *infile = NULL;
    *outfile = NULL;

    char *tok = strtok(stage, " \t");
    while (tok != NULL) {
        // Because the shell already handled the file redirection, we want to pass clean args to execvp
        // If the command is: sort < input.txt -r, keeping "-r" in args preserves all flags
        if (strcmp(tok, "<") == 0) {
            char *file = strtok(NULL, " \t");
            if (file == NULL) return -1;
            strip_outer_quotes(file);
            *infile = file;
        } else if (strcmp(tok, ">") == 0) {
            // Assume next token is the file to write to
            char *file = strtok(NULL, " \t");
            if (file == NULL) return -1;
            strip_outer_quotes(file);
            *outfile = file;
        } else {
            strip_outer_quotes(tok);
            if (argc < MAX_ARGS - 1) {
                args[argc++] = tok;
            }
        }
        tok = strtok(NULL, " \t");
    }
    args[argc] = NULL;
    return (argc > 0) ? 0 : -1;
}

// Handle redirect stdin ('<') and stdout ('>') using file descriptors and dup2
// Changes the underlying file descriptors (what the OS and child programs after execvp use)
// Return 0 if successful, -1 if something broke
int applyRedirection(const char *infile, const char *outfile) {
    if (infile != NULL) {
        int fd_in = open(infile, O_RDONLY);
        if (fd_in < 0) return -1;
        if (dup2(fd_in, STDIN_FILENO) < 0) {
            close(fd_in);
            return -1;
        }
        close(fd_in);
    }

    if (outfile != NULL) {
        int fd_out = open(outfile, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd_out < 0) return -1;
        if (dup2(fd_out, STDOUT_FILENO) < 0) {
            close(fd_out);
            return -1;
        }
        close(fd_out);
    }

    return 0;
}

// Xử lý lệnh nội bộ (trả về 1 nếu đã thực thi xong lệnh nội bộ, 0 nếu là lệnh ngoài)
int handleBuiltIn(char **args, const char *infile, const char *outfile) {
    if (args[0] == NULL) return 1;

    // when 2 strings are equal, strcmp returns 0
    if (strcmp(args[0], "exit") == 0) {
        exit(0);
    }

    if (strcmp(args[0], "help") == 0) {
        pid_t pid = fork();
        if (pid == 0) {
            restore_child_signals();
            if (applyRedirection(infile, outfile) < 0) {
                _exit(1);
            }
            printf("Commands: cat, echo, ls, touch, pwd, mkdir, rm, cp, mv, "
                   "top, ps, sort, date, who, less, help, grep, more\n");
            fflush(stdout);
            _exit(0);
        } else if (pid > 0) {
            pid_t one[1] = {pid};
            set_active_pids(one, 1);
            while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {
            }
            clear_active_pids();
        }
        return 1;
    }

    return 0;
}

// Function to execute a normal (non-piped) command
/* fork() tách tiến trình con -> applyRedirection() dùng open() + dup2()
đổi STDIN_FILENO/ STDOUT_FILENO -> execvp() chạy chương trình mới 
-> tiến trình cha gọi waitpid() chờ con xong
*/
void executeCommand(char **args, const char *infile, const char *outfile) {
    // Fork and exec
    // Because fork is done after we split the command line, both parent and child have a copy
    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        return;
    }

    if (pid > 0) {
        // We are the parent: wait for the child to finish
        pid_t one[1] = {pid};
        set_active_pids(one, 1);
        while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {
        }
        clear_active_pids();
    } else {
        // We are the child
        restore_child_signals();
        if (applyRedirection(infile, outfile) < 0) {
            fprintf(stderr, "Could not redirect\n");
            _exit(1);
        }

        // execvp searches through PATH and replaces child memory with the target program
        if (execvp(args[0], args) < 0) {
            // Something went wrong with exec
            perror("Command failed");
        }
        _exit(1);
    }
}

// Function to execute n_cmds commands connected by pipes (hỗ trợ cả >= 2 lệnh)
// fd[0]: read
// fd[1]: write
//Nối stdout của lệnh i vào stdin của lệnh i+1 qua pipe() và dup2(), đồng thời đóng các đầu fd dư để không bị treo hoặc rò rỉ file descriptor
void executePipeMulti(char *cmds[], int n_cmds) {
    int prev_fd = -1;
    pid_t pids[MAX_CMDS];
    int spawned = 0;

    for (int i = 0; i < n_cmds; i++) {
        int fd[2] = {-1, -1};
        if (i < n_cmds - 1) {
            if (pipe(fd) < 0) { // Create pipe
                perror("pipe");
                if (prev_fd != -1) close(prev_fd);
                set_active_pids(pids, spawned);
                for (int k = 0; k < spawned; k++) {
                    while (waitpid(pids[k], NULL, 0) < 0 && errno == EINTR) {
                    }
                }
                clear_active_pids();
                return;
            }
        }

        pid_t p = fork();
        if (p < 0) {
            perror("fork");
            if (prev_fd != -1) close(prev_fd);
            if (i < n_cmds - 1) {
                close(fd[0]);
                close(fd[1]);
            }
            set_active_pids(pids, spawned);
            for (int k = 0; k < spawned; k++) {
                while (waitpid(pids[k], NULL, 0) < 0 && errno == EINTR) {
                }
            }
            clear_active_pids();
            return;
        }

        if (p == 0) {
            restore_child_signals();

            // Nếu có pipe trước: bắt fd 0 (STDIN_FILENO) trỏ sang đầu đọc của pipe trước,
            // khi lệnh đọc dữ liệu chuẩn -> đọc từ đầu đọc của pipe
            if (i > 0) {
                dup2(prev_fd, STDIN_FILENO);
            }

            // Nếu còn pipe sau: bắt fd 1 (STDOUT_FILENO) trỏ sang fd[1],
            // mọi thứ lệnh in ra màn hình sẽ chảy vào đầu ghi của pipe
            if (i < n_cmds - 1) {
                dup2(fd[1], STDOUT_FILENO);
            }

            // Đóng các bản sao fd của pipe trong tiến trình con vì STDIN/STDOUT đã giữ liên kết
            // (nếu không đóng đầu đọc dư thừa, tiến trình có thể giữ thừa fd không cần thiết)
            if (i > 0) {
                close(prev_fd);
            }
            if (i < n_cmds - 1) {
                close(fd[0]);
                close(fd[1]);
            }

            char *args[MAX_ARGS];
            char *infile = NULL, *outfile = NULL;
            if (parseStageAndRedirect(cmds[i], args, &infile, &outfile) < 0) {
                _exit(1);
            }
            if (applyRedirection(infile, outfile) < 0) {
                fprintf(stderr, "Could not redirect\n");
                _exit(1);
            }

            if (strcmp(args[0], "help") == 0) {
                printf("Commands: cat, echo, ls, touch, pwd, mkdir, rm, cp, mv, "
                       "top, ps, sort, date, who, less, help, grep, more\n");
                fflush(stdout);
                _exit(0);
            }

            // Biến tiến trình con thành chương trình args[0]. Nếu thành công, code bên dưới không chạy
            execvp(args[0], args);
            perror("Pipe cmd failed");
            _exit(1);
        }

        // Chỉ tiến trình cha mới tới dòng này
        // (vì tiến trình con nếu execvp thành công đã bị thay thế, nếu lỗi đã gọi _exit(1))
        pids[spawned++] = p;
        if (prev_fd != -1) {
            close(prev_fd);
        }
        if (i < n_cmds - 1) {
            // Tiến trình cha không ghi vào pipe này nên đóng fd[1], giữ fd[0] cho lệnh kế tiếp
            close(fd[1]);
            prev_fd = fd[0];
        } else {
            prev_fd = -1;
        }
    }

    set_active_pids(pids, spawned);
    // Chờ tất cả tiến trình con hoàn tất
    for (int i = 0; i < spawned; i++) {
        while (waitpid(pids[i], NULL, 0) < 0 && errno == EINTR) {
        }
    }
    clear_active_pids();
}

// String to hold input buffer
int main(void) {
    char input[MAX_INPUT];

    setup_shell_signals();

    while (1) {
        //Nhận dòng lệnh từ bàn phím
        if (takeInput(input) < 0) {
            break;
        }
        if (strlen(input) == 0) continue;

        //Xử lý `...`
        if (expand_backquotes(input, sizeof(input)) < 0) {
            fprintf(stderr, "Backquote expansion failed\n");
            continue;
        }

        //tách pipe |, tách đối số, tách < và >
        char *cmds[MAX_CMDS];
        int n_cmds = parsePipeMulti(input, cmds);
        if (n_cmds <= 0) continue;

        if (n_cmds > 1) {
            executePipeMulti(cmds, n_cmds);
        } else {
            char *args[MAX_ARGS];
            char *infile = NULL, *outfile = NULL;
            if (parseStageAndRedirect(cmds[0], args, &infile, &outfile) < 0) {
                continue;
            }
            //thực thi lệnh
            if (handleBuiltIn(args, infile, outfile)) continue;
            executeCommand(args, infile, outfile);
        }
    }

    return 0;
}