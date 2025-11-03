#include <iostream>
#include <cstdlib>
#include <ctime>
#include <cstring>
#include <fcntl.h>

#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <vector>
#include <string>

#include "Tokenizer.h"

// all the basic colours for a shell prompt
#define RED     "\033[1;31m"
#define GREEN	"\033[1;32m"
#define YELLOW  "\033[1;33m"
#define BLUE	"\033[1;34m"
#define WHITE	"\033[1;37m"
#define NC      "\033[0m"

using namespace std;

int main () {
    // Vector to track background process IDs
    vector<pid_t> background_pids;
    string prev_dir = "";  // Track previous directory for 'cd -'
    
    for (;;) {
        // Reap background processes before showing new prompt
        for (auto it = background_pids.begin(); it != background_pids.end();) {
            int status = 0;
            if (waitpid(*it, &status, WNOHANG) > 0) {
                // Process has finished, remove from vector
                it = background_pids.erase(it);
            } else {
                ++it;
            }
        }
        
        // need date/time, username, and absolute path to current dir
        char username[256];
        if (getenv("USER")) {
            strcpy(username, getenv("USER"));
        } else {
            strcpy(username, "user");
        }
        
        char cwd[1024];
        if (!getcwd(cwd, sizeof(cwd))) {
            perror("getcwd");
        }
        
        time_t now = time(nullptr);
        char* time_str = ctime(&now);
        if (time_str) {
            time_str[strlen(time_str) - 1] = '\0';  // Remove newline
        }
        
        cout << time_str << " " << username << ":" << cwd << "$ ";
        
        // get user inputted command
        string input;
        getline(cin, input);

        if (input == "exit") {  // print exit message and break out of infinite loop
            cout << RED << "Now exiting shell..." << endl << "Goodbye" << NC << endl;
            break;
        }

        // get tokenized commands from user input
        Tokenizer tknr(input);
        if (tknr.hasError()) {  // continue to next prompt if input had an error
            continue;
        }

        // Handle cd command (built-in, no fork/exec)
        if (tknr.commands.size() > 0 && tknr.commands[0]->args.size() > 0 && 
            tknr.commands[0]->args[0] == "cd") {
            string target_dir;
            if (tknr.commands[0]->args.size() == 1) {
                // cd with no arguments goes to home directory
                target_dir = getenv("HOME") ? getenv("HOME") : ".";
            } else {
                target_dir = tknr.commands[0]->args[1];
                if (target_dir == "-") {
                    // cd - goes to previous directory
                    if (prev_dir == "") {
                        continue;  // No previous directory
                    }
                    target_dir = prev_dir;
                }
            }
            
            // Save current directory before changing
            char current_dir[1024];
            if (getcwd(current_dir, sizeof(current_dir))) {
                prev_dir = current_dir;
            }
            
            if (chdir(target_dir.c_str()) < 0) {
                perror("chdir");
            }
            continue;  // Skip to next iteration
        }
        
        // // print out every command token-by-token on individual lines
        // // prints to cerr to avoid influencing autograder
        // for (auto cmd : tknr.commands) {
        //     for (auto str : cmd->args) {
        //         cerr << "|" << str << "| ";
        //     }
        //     if (cmd->hasInput()) {
        //         cerr << "in< " << cmd->in_file << " ";
        //     }
        //     if (cmd->hasOutput()) {
        //         cerr << "out> " << cmd->out_file << " ";
        //     }
        //     cerr << endl;
        // }

        // Check if this is a piped command or single command
        bool is_piped = tknr.commands.size() > 1;
        
        if (!is_piped) {
            // Single command execution
            Command* cmd = tknr.commands[0];
            
            pid_t pid = fork();
            if (pid < 0) {
                perror("fork");
                exit(2);
            }
            
            if (pid == 0) {
                // Child process
                // Handle input redirection
                if (cmd->hasInput()) {
                    int fd_in = open(cmd->in_file.c_str(), O_RDONLY);
                    if (fd_in < 0) {
                        perror("open input");
                        exit(2);
                    }
                    dup2(fd_in, 0);
                    close(fd_in);
                }
                
                // Handle output redirection
                if (cmd->hasOutput()) {
                    int fd_out = open(cmd->out_file.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
                    if (fd_out < 0) {
                        perror("open output");
                        exit(2);
                    }
                    dup2(fd_out, 1);
                    close(fd_out);
                }
                
                // Convert args vector to char* array
                vector<char*> args_vec;
                for (size_t i = 0; i < cmd->args.size(); i++) {
                    args_vec.push_back((char*)cmd->args[i].c_str());
                }
                args_vec.push_back(nullptr);
                char** args = args_vec.data();
                
                if (execvp(args[0], args) < 0) {
                    perror("execvp");
                    exit(2);
                }
            } else {
                // Parent process
                if (cmd->isBackground()) {
                    // Background process - don't wait, add to list
                    background_pids.push_back(pid);
                } else {
                    // Foreground process - wait for completion
                    int status = 0;
                    waitpid(pid, &status, 0);
                    if (status > 1) {
                        exit(status);
                    }
                }
            }
        } else {
            // Piped command execution
            // Save original stdin
            int stdin_copy = dup(0);
            
            vector<pid_t> child_pids;
            int fd[2];
            
            for (size_t i = 0; i < tknr.commands.size(); i++) {
                Command* cmd = tknr.commands[i];
                bool is_first = (i == 0);
                bool is_last = (i == tknr.commands.size() - 1);
                
                // Create pipe if not last command
                if (!is_last) {
                    if (pipe(fd) < 0) {
                        perror("pipe");
                        exit(2);
                    }
                }
                
                pid_t pid = fork();
                if (pid < 0) {
                    perror("fork");
                    exit(2);
                }
                
                if (pid == 0) {
                    // Child process
                    // Handle input redirection for first command
                    if (is_first && cmd->hasInput()) {
                        int fd_in = open(cmd->in_file.c_str(), O_RDONLY);
                        if (fd_in < 0) {
                            perror("open input");
                            exit(2);
                        }
                        dup2(fd_in, 0);
                        close(fd_in);
                    }
                    
                    // Redirect stdout to pipe if not last command
                    if (!is_last) {
                        dup2(fd[1], 1);
                    }
                    
                    // Handle output redirection for last command
                    if (is_last && cmd->hasOutput()) {
                        int fd_out = open(cmd->out_file.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
                        if (fd_out < 0) {
                            perror("open output");
                            exit(2);
                        }
                        dup2(fd_out, 1);
                        close(fd_out);
                    }
                    
                    // Close pipe descriptors in child
                    if (!is_last) {
                        close(fd[0]);
                        close(fd[1]);
                    }
                    
                    // Convert args vector to char* array
                    vector<char*> args_vec;
                    for (size_t j = 0; j < cmd->args.size(); j++) {
                        args_vec.push_back((char*)cmd->args[j].c_str());
                    }
                    args_vec.push_back(nullptr);
                    char** args = args_vec.data();
                    
                    if (execvp(args[0], args) < 0) {
                        perror("execvp");
                        exit(2);
                    }
                } else {
                    // Parent process
                    if (!is_last) {
                        // Close write end of pipe
                        close(fd[1]);
                        // Redirect stdin to read end of pipe for next iteration
                        dup2(fd[0], 0);
                        close(fd[0]);
                    }
                    child_pids.push_back(pid);
                }
            }
            
            // Restore original stdin
            dup2(stdin_copy, 0);
            close(stdin_copy);
            
            // Wait for all child processes
            int status = 0;
            for (pid_t pid : child_pids) {
                if (tknr.commands.back()->isBackground()) {
                    // If last command is background, add all pids to background list
                    background_pids.push_back(pid);
                } else {
                    // Foreground process - wait for completion
                    waitpid(pid, &status, 0);
                    if (status > 1) {
                        exit(status);
                    }
                }
            }
        }
    }
    
    return 0;
}
