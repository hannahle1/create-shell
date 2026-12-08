#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <sys/wait.h>

#define MAX_INPUT 1024
#define MAX_ARGS 64

void takeInput(char *input){
    printf("it007sh> ");
    if (fgets(input, MAX_INPUT, stdin) == NULL){
        exit(0);
    }
    input[strcspn(input, "\n")] = 0;
}

void parseInput(char *input, char **args){
    int i = 0;
    args[i] = strtok(input, " ");
    while (args[i] != NULL && i < MAX_ARGS - 1){
        i++;
        args[i] = strtok(NULL, " ");
    }
}

void executeCommand(char **args){
    pid_t pid = fork();
    if (pid == 0){
        if (execvp(args[0], args) < 0){
            perror("Command failed");
        }
        exit(1);
    }else{
        wait(NULL);
    }
}

void executePipe(char **args1, char **args2){
    int fd[2];
    pipe(fd);
    pid_t p1 = fork();
    if(p1 == 0){
        
    }
}
