/*
-fork: spawn a new process
-exec: run the command
-system: use the existing shell to run the command
-
+when the fork function returns, it'll pass back either 0 or PID of the newly created process
+the one that invoked fork will get PID of the child process back
+the child will get a 0 back 
-> they can tell who they are
-If we're the parent, wait for the child to finish
-execlp: p - path -> automatically search throught the search path and find the command we wanna run 
execlp(command name, command name and full command line) -> allowing lying
-exec: wipe the memory of the current process and replaces it with the process we wanna run and sets it going
-'>': we have to hijack the standard output that would have appeared on the screen to the file, the command we're running doesn't need to know the hijack happened -> it still thinks that it's writing to the screen
-stdin: standard input (file descriptor 0), where programs like sort, cat and scanf read input from
-stdout: standard output (file descriptor 1), where programs like printf and puts write output to 
*/
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <sys/wait.h>

int handle_redirect_out(char *args[]);
int handle_redirect_in(char *args[]);

int main(int argc, char *argv[]){
    while(1){
        //String to hold input buffer
        char buf[1024];

        //Prompt
        printf("it007sh> ");
        fflush(stdout);

        //Get input from keyboard
        fgets(buf, 1024, stdin);

        //Trim newline: so command names and arguments do not contain \n
        char *nl = strchr(buf, '\n');
        if (nl) *nl = '\0';

        //Split buf in args
        //find the delimiter that exists between the words in a string
        //split the string up into those individual words
        //first strtok: return a pointer to the 'l' and insert NULL after 's'
        //call strtok repeatedly
        char *args[20];
        int nargs = 0;
        args[nargs] = strtok(buf, " ");
        while (args[nargs] != NULL){
            args[++nargs] = strtok(NULL, " "); //NULL because we're tokenizing the same string
        }
        if (args[0] == NULL) continue;
        if (strcmp(args[0], "exit") == 0) exit(0); //when 2 strings are equal, return 0

        //Fork and exec
        pid_t pid = fork();

        //Because fork is done after we split the command line into the array -> both the parent and the child have a copy of the command line
        if (pid > 0){
            // We are the parent
            wait(NULL);
        }
        else{
            if (handle_redirect_out(args) == -1){
                fprintf(stderr, "Could not redirect\n");
                exit(1);
            };
            
            if(handle_redirect_in(args) == -1){
                fprintf(stderr, "Could not redirect\n");
                exit(1);
            }

            // We are the child
            // int status = execlp(buf, buf, NULL); -> if exec works, it never returns
            // execlp expects ("ls", "-l", NULL)
            // but passing buf like this: execlp(buf, buf, NULL) treats "ls -l" as one single command name rather than command "ls" plus flag "-l"
            execvp(args[0], args);

            // Something went wrong with exec
            fprintf(stderr, "Could not exec %s\n", buf);
        }
    }
}

//Handle redirect stdout
//Return 1 if successful
//Return 0 if no redirect was needed
//Return -1 if sth broke
int handle_redirect_out(char *args[]){
    for (int i = 0; args[i] != NULL; ++i){
        if (strcmp(args[i], ">") == 0){
            //Assume next arg is the file to write to
            //Open the args[i+1] (file) for writing and replace the stdout with this new file, not only the abstraction layer but also the file descriptor  
            //It changes the underlying file descriptor (what the OS and child programs after execvp use)
            stdout = freopen(args[i+1], "w", stdout); //w: write, instead of assigning it to a new file pointer, we assign it to the existing stdout
            if (stdout == NULL) return -1;

            //Terminate args at the ">" symbol
            args[i] = NULL;
            return 1;
        }
    }
    return 0;
}

//args = ["sort", "input.txt", NULL] để tự sort mở file
//Because the shell already handled the file redirection, you want to pass ["sort", NULL] to execvp
//If the command is: sort < input.txt -r, simply setting args[i] = NULL would also drop "r" from args
//args = ["sort", NULL], but we want it to be args = ["sort", "-r", NULL] -> shift remaining elements left
int handle_redirect_in(char *args[]){
    for (int i = 0; args[i] != NULL; ++i){
        if (strcmp(args[i], "<") == 0){
            stdin = freopen(args[i+1], "r", stdin);
            if (stdin == NULL) return -1;
            args[i] = NULL;
            return 1;
        }
    }
    return 0;
}

//pipe: a buffer saved in memory, we can write and read from it
//pipe takes in an array of 2 integers
//file descriptor: a key to access a file, so we know where to either read or write data
//2 file descriptors are inherited by the other process -> 4 descriptors
/*void execute_pipe(char *left_str, char *right_str){
    int fd[2];
    //fd[0]: read
    //fd[1]: write
    if (pipe(fd) == -1){
        printf("An error ocurred with opening the pipe\n");
        return 1;
    }
    int id = fork();
    if(id == -1){
        printf("An error ocurred with fork\n");
        return 4;
    }
    if (id == 0){
        //child process
        close(fd[0]);
        int x;
        printf("Input a number: ");
        scanf("%d", &x);
        //want this x to be sent to the parent process
        if (write(fd[1], &x, sizeof(int)) == -1){
            printf("An error ocurred with writing to the pipe\n");
            return 2;
        }
        close(fd[1]);

    }else{
        //parent process
        close(fd[1]);
        int y;
        if (read(fd[0], &y, sizeof(int)) == -1){
            printf("An error ocurred with reading to the pipe\n");
            return 2;
        }
        close(fd[0]);
        printf("Got from child process %d\n", y); 
    }
}
*/

void execute_pipe(char *left_str, char *right_str){
    int fd[2];
    //fd[0]: read
    //fd[1]: write
    if (pipe(fd) == -1){
        print('An error ocurred with opening the pipe\n');
        return 1;
    }
    int id = fork();
    if (id == -1){
        print('An error ocurred with fork\n');
        return 2;
    }
    if (id == 0){
        //child
        close(fd[0]);
        int x;
    
    }
}

