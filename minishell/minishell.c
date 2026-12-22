/* MiniShell */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <signal.h>
#include <errno.h>


#define MAX_ARGS 64
#define MAX_COMMANDS 16
#define MAX_ITEMS 256

// ANSI colours
#define BLUE "\033[1;34m"
#define GREEN "\033[1;32m"
#define YELLOW "\033[1;33m"
#define RESET "\033[0m"

typedef struct {
	char *argv[MAX_ARGS];
	int argc;

	char *input_file;
	char *output_file;
} Command;

typedef struct {
	Command commands[MAX_COMMANDS];
	int count;
} Pipeline;

int is_builtin(char *command) {
	if (strcmp(command, "cd") == 0 ||
	    strcmp(command, "pwd") == 0 ||
	    strcmp(command, "exit") == 0) {
		return 1;
	}
	return 0;
}

int execute_builtin(char *argv[]) {
	if (strcmp(argv[0], "cd") == 0) {
		char *directory;

		if (argv[1] == NULL)
			directory = getenv("HOME");
		else
			directory = argv[1];

		if (directory == NULL) {
			fprintf(stderr, "cd: HOME is not set\n");
			return 1;
		}

		if (chdir(directory) != 0) {
			perror("cd");
			return 1;
		}
		return 0;
	}
	else if (strcmp(argv[0], "pwd") == 0) {
		char cwd[1024];
		if (getcwd(cwd, sizeof(cwd)) != NULL)
			printf("%s\n", cwd);

		else {
			perror("getcwd");
			return 1;
		}
		return 0;
	}
	return 1;
}

int parse_commands(char *items[], int count, Pipeline *pipeline) {
	memset(pipeline, 0, sizeof(Pipeline));

	pipeline->count = 1;

	Command *cmd = &pipeline->commands[0];

	for (int i = 0; i < count; i++) {
		char *item = items[i];

		if (strcmp(item, "|") == 0) {
			if (cmd->argc == 0) {
				fprintf(stderr, "Invalid pipe\n");
				return -1;
			}

			if (pipeline->count >= MAX_COMMANDS) {
				fprintf(stderr, "Too many commands\n");
				return -1;
			}
			pipeline->count++;
			cmd = &pipeline->commands[pipeline->count - 1];
			continue;
		}

		if (strcmp(item, "<") == 0) {
			if (cmd->input_file != NULL || i + 1 >= count) {
				fprintf(stderr, "Invalid input redirection\n");
				return -1;
			}
			if (strcmp(items[i+1], "|") == 0 ||
			    strcmp(items[i+1], "<") == 0 ||
			    strcmp(items[i+1], ">") == 0) {
				fprintf(stderr, "Invalid input filename\n");
				return -1;
			}
			cmd->input_file = items[++i];
			continue;
		}

		if (strcmp(item, ">") == 0) {
			if (cmd->output_file != NULL || i + 1 >= count) {
				fprintf(stderr, "Invalid output redirection\n");
				return -1;
			}
			if (strcmp(items[i+1], "|") == 0 ||
			    strcmp(items[i+1], "<") == 0 ||
			    strcmp(items[i+1], ">") == 0) {
				fprintf(stderr, "Invalid output filename\n");
				return -1;
			}
			cmd->output_file = items[++i];
			continue;
		}

		if (cmd->argc >= MAX_ARGS - 1) {
			fprintf(stderr, "Too many arguments\n");
			return -1;
		}
		cmd->argv[cmd->argc++] = item;
	}

	for (int i = 0; i < pipeline->count; i++) {
		Command *c = &pipeline->commands[i];

		if (c->argc == 0) {
			fprintf(stderr, "Empty command\n");
			return -1;
		}
		c->argv[c->argc] = NULL;
	}
	return 0;
}

int apply_redirections(Command *cmd) {
	int fd;

	if (cmd->input_file != NULL) {
		fd = open(cmd->input_file, O_RDONLY);
		if (fd < 0) {
			perror("open input");
			return -1;
		}

		if (dup2(fd, STDIN_FILENO) < 0) {
			perror("dup2 input");
			close(fd);
			return -1;
		}
		close(fd);
	}

	if (cmd->output_file != NULL) {
		fd = open(cmd->output_file, O_WRONLY | O_CREAT | O_TRUNC, 0644);

		if(fd < 0) {
			perror("open output");
			return -1;
		}

		if (dup2(fd, STDOUT_FILENO) < 0) {
			perror("dup2 output");	
			close(fd);
			return -1;
		}
		close(fd);
	}
	return 0;
}

void execute_child(Command *cmd) {
	if (apply_redirections(cmd) < 0)
		_exit(1);

	if (is_builtin(cmd->argv[0])) {
		int result = execute_builtin(cmd->argv);
		fflush(NULL);
		_exit(result);
	}
	execvp(cmd->argv[0], cmd->argv);
	perror("execvp");
	_exit(127);
}

int execute_pipeline(Pipeline *pipeline) {
	int count = pipeline->count;

	if (count == 1 && is_builtin(pipeline->commands[0].argv[0])) {
		Command *cmd = &pipeline->commands[0];

		if (cmd->input_file != NULL || cmd->output_file != NULL) {
			fprintf(stderr, "Built-in redirection not supported yet\n");
			return 1;
		}
		if (strcmp(cmd->argv[0], "exit") == 0)
			return -1;

		return execute_builtin(cmd->argv);
	}

	// create pipes
	int pipes[MAX_COMMANDS - 1][2];

	for (int i = 0; i < count - 1; i++) {
		if (pipe(pipes[i]) < 0) {
			perror("pipe");

			for (int j = 0; j < i; j++) {
				close(pipes[j][0]);
				close(pipes[j][1]);
			}
			return 1;
		}
	}

	//store chlid process ids
	pid_t pids[MAX_COMMANDS];

	int created = 0;

	for (int i = 0; i < count; i++) {
		pid_t pid = fork();

		if (pid < 0) {
			perror("fork");
			break;
		}

		if (pid == 0) {
			if (i > 0) {
				if(dup2(pipes[i-1][0], STDIN_FILENO) < 0) {
					perror("dup2 pipe input");
					_exit(1);
				}
			}

			if (i < count - 1) {
				 if(dup2(pipes[i][1], STDOUT_FILENO) < 0) {
					perror("dup2 pipe output");
					_exit(1);
				}
			}

			for (int j = 0; j < count - 1; j++) {
				close(pipes[j][0]);
				close(pipes[j][1]);
			}

			execute_child(&pipeline->commands[i]);
		}
		else
			pids[created++] = pid;
	}

	for (int i = 0; i < count - 1; i++) {
		close(pipes[i][0]);
		close(pipes[i][1]);
	}

	// handle fork failure
	if (created != count) {

		for (int i = 0; i < created; i++)
			kill(pids[i], SIGTERM);

		for (int i = 0; i < created; i++) {
			while(waitpid(pids[i], NULL, 0) < 0 && errno == EINTR) {}
		}
		return 1;
	}

	int result = 0;
	for (int i = 0; i < count; i++) {
		int status;
		pid_t w;

		do {
			w = waitpid(pids[i], &status, 0);
		}
		while (w < 0 && errno == EINTR);

		if (w < 0) {
			perror("waitpid");
			result = 1;
			continue;
		}

		if (i == count - 1) {
			if (WIFEXITED(status))
				result = WEXITSTATUS(status);

			else if (WIFSIGNALED(status))
				result = 128 + WTERMSIG(status);
		}
	}
	return result;
}

int main(void) {

	char *line = NULL;
	size_t capacity = 0;

	while (1) {
		char cwd[1024];

		if (isatty(STDOUT_FILENO)) {
			if(getcwd(cwd, sizeof(cwd)) != NULL) {
				char *home = getenv("HOME");

				char *display_path = cwd;
				char path[1024];

				if (home != NULL &&
				    strncmp(cwd, home, strlen(home)) == 0 &&
				    (cwd[strlen(home)] == '/' || cwd[strlen(home)] == '\0')) {

					display_path = cwd + strlen(home);
					snprintf(path, sizeof(path), "~%s", display_path);
				}
				else {
					snprintf(path, sizeof(path), "%s", display_path);
				}
				printf(BLUE "minishell:" RESET
					GREEN "%s" RESET
					YELLOW "$ " RESET, path);
			}
			else
				printf("minishell$ ");
		}
		else
			printf("minishell$ ");

		fflush(stdout);

		// read user input
		ssize_t length = getline(&line, &capacity, stdin);

		if (length == -1) {
			printf("\n Minishell terminated.\n");
			break;
		}

		// remove newline
		line[strcspn(line, "\n")] = '\0';

		// ignore empty commands
		if (strlen(line) == 0)
			continue;

		// separate input into items
		char *items[MAX_ITEMS];

		int item_count = 0;
		char *item = strtok(line, " \t");

		int too_many = 0;

		while (item != NULL) {
			if(item_count >= MAX_ITEMS) {
				fprintf(stderr, "Too many items\n");
				too_many = 1;
				break;
			}
			items[item_count++] = item;
			item = strtok(NULL, " \t");
		}
		if (too_many || item_count == 0)
			continue;

		Pipeline pipeline;
		if (parse_commands(items, item_count, &pipeline) < 0)
			continue;

		int result = execute_pipeline(&pipeline);

		if (result == -1)
			break;
	}

	free(line);
	printf("\nMinishell terminated.\n");

	return 0;
}
