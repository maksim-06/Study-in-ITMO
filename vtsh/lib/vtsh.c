#define _POSIX_C_SOURCE 200809L

#include "vtsh.h"

#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

// ---------------------
typedef enum {
  OP_NONE,
  OP_SEQ,
  OP_AND,
  OP_OR
} OperatorType;


typedef struct {
  char** argv;
  OperatorType next_op;
} Command;

typedef struct {
  Command* commands;
  size_t count;
} ExecutionPlan;
// ---------------------


const char* vtsh_prompt() {
  return "vtsh> ";
}

static bool is_blank_line(const char* str) {
  for (size_t i = 0; str[i] != '\0'; ++i) {
    if (!isspace((unsigned char) str[i])) {
      return false;
    }
  }
  return true;
}

static OperatorType parse_operator(const char* token) {
  if (strcmp(token, ";") == 0) {
    return OP_SEQ;
  }
  
  if (strcmp(token, "&&") == 0) {
    return OP_AND;
  }

  if (strcmp(token, "||") == 0) {
    return OP_OR;
  }

  return OP_NONE;
}

static void free_execution_plan(ExecutionPlan* plan) {
  if (plan == NULL) {
    return;
  }

  for (size_t i = 0; i < plan -> count; ++i) {
    free(plan->commands[i].argv);
  }

  free(plan -> commands);
  plan -> commands = NULL;
  plan -> count = 0;
}

static bool parse_line(char* line, ExecutionPlan* plan) {
  plan -> commands = NULL;
  plan -> count = 0;

  size_t cmd_cap = 4;
  plan -> commands = malloc(cmd_cap * sizeof(Command));
  
  if (plan -> commands == NULL) {
    perror("malloc");
    return false;
  }

  size_t arg_cap = 8;
  size_t arg_count = 0;
  char** cur_argv = malloc(arg_cap * sizeof(char*));

  if (cur_argv == NULL) {
    perror("malloc");
    free(plan -> commands);
    plan -> commands = NULL;
    return false;
  }

  char* saveptr = NULL;
  char* token = strtok_r(line, " \t\n", &saveptr);

  while (token != NULL) {
    OperatorType op = parse_operator(token);

    if (op != OP_NONE) {
      if (arg_count == 0) {
        fprintf(stderr, "vtsh: syntax error near unexpected token `%s'\n", token);
        free(cur_argv);
        free_execution_plan(plan);
        return false;
      }

      cur_argv[arg_count] = NULL;

      if (plan -> count >= cmd_cap) {
        cmd_cap *= 2;
        Command* new_cmds = realloc(plan->commands, cmd_cap * sizeof(Command));
        if (new_cmds == NULL) {
          perror("realloc");
          free(cur_argv);
          free_execution_plan(plan);
          return false;
        }
        plan -> commands = new_cmds;
      }

      plan->commands[plan->count].argv = cur_argv;
      plan->commands[plan->count].next_op = op;
      plan->count++;

      arg_cap = 8;
      arg_count = 0;
      cur_argv = malloc(arg_cap * sizeof(char*));
      if (cur_argv == NULL) {
        perror("malloc");
        free_execution_plan(plan);
        return false;
      }
    } else {
      if (arg_count + 1 >= arg_cap) {
        arg_cap *= 2;
        char** new_argv = realloc(cur_argv, arg_cap * sizeof(char*));
        if (new_argv == NULL) {
          perror("realloc");
          free(cur_argv);
          free_execution_plan(plan);
          return false;
        }

        cur_argv = new_argv;
      }

      cur_argv[arg_count++] = token;
    }

    token = strtok_r(NULL, " \t\n", &saveptr);
  }

  if (arg_count == 0) {
    fprintf(stderr, "vtsh: syntax error: unexpected end of command\n");
    free(cur_argv);
    free_execution_plan(plan);
    return false;
  }

  cur_argv[arg_count] = NULL;
  if (plan->count >= cmd_cap) {
    cmd_cap *= 2;
    Command* new_cmds = realloc(plan->commands, cmd_cap * sizeof(Command));
    if (new_cmds == NULL) {
      perror("realloc");
      free(cur_argv);
      free_execution_plan(plan);
      return false;
    }
    plan->commands = new_cmds;
  }

  plan->commands[plan->count].argv = cur_argv;
  plan->commands[plan->count].next_op = OP_NONE;
  plan->count++;

  return true;
}




static int decode_wait_status(int raw_status) {
  if (WIFEXITED(raw_status)) {
    return WEXITSTATUS(raw_status);
  }

  if (WIFSIGNALED(raw_status)) {
    return 128 + WTERMSIG(raw_status);
  }
  return 1;
}

static void try_exec_shebang(char** argv) {
  if (access(argv[0], X_OK) != 0) {
    return;
  }

  FILE* file = fopen(argv[0], "r");
  if (file == NULL) {
    return;
  }

  char header[256];
  if (fgets(header, sizeof(header), file) == NULL) {
    fclose(file);
    return;
  }
  fclose(file);

  if (header[0] != '#' || header[1] != '!') {
    return;
  }

  char* saveptr = NULL;
  char* interpreter = strtok_r(header + 2, " \t\n", &saveptr);
  if (interpreter == NULL) {
    return;
  }
  char* opt_arg = strtok_r(NULL, " \t\n", &saveptr);

  size_t count = 0;
  while (argv[count] != NULL) {
    count++;
  }

  char** new_argv = malloc((count + 3) * sizeof(char*));
  if (new_argv == NULL) {
    return;
  }

  size_t k = 0;
  new_argv[k++] = interpreter;
  if (opt_arg != NULL) {
    new_argv[k++] = opt_arg;
  }
  for (size_t i = 0; i <= count; ++i) {
    new_argv[k++] = argv[i];
  }

  execve(new_argv[0], new_argv, environ);
  free(new_argv);
}

static int run_external_command(char** argv) {
  if (argv[0][0] != '/') {
    fprintf(stderr, "vtsh: %s: command must be specified by absolute path\n", argv[0]);
    return 127;
  }

  pid_t pid = fork();
  if (pid < 0) {
    perror("fork");
    return 1;
  }

  if (pid == 0) {
    try_exec_shebang(argv);
    execve(argv[0], argv, environ);

    int err = errno;
    fprintf(stderr, "vtsh: %s: %s\n", argv[0], strerror(err));
    if (err == ENOENT || err == ENOTDIR) {
      _exit(127);
    }
    _exit(126);
  }

  int raw_status = 0;
  while (waitpid(pid, &raw_status, 0) < 0) {
    if (errno == EINTR) {
      continue;
    }
    perror("waitpid");
    return 1;
  }

  return decode_wait_status(raw_status);
}

static int run_builtin_cd(char** argv) {
  const char* target_dir = argv[1];

  if (target_dir == NULL) {
    target_dir = getenv("HOME");
    if (target_dir == NULL) {
      fprintf(stderr, "vtsh: cd: HOME not set\n");
      return 1;
    }
  } else if (argv[2] != NULL) {
    fprintf(stderr, "vtsh: cd: too many arguments\n");
    return 1;
  }

  if (chdir(target_dir) != 0) {
    fprintf(stderr, "vtsh: cd: %s: %s\n", target_dir, strerror(errno));
    return 1;
  }

  return 0;
}



static int execute_plan(const ExecutionPlan* plan, int* last_status, bool* should_exit) {
  bool should_run = true;

  for (size_t i=0; i < plan->count; ++i) {
    const Command* cmd = &plan->commands[i];

    if (should_run) {
      if (strcmp(cmd->argv[0], "exit") == 0) {
        *should_exit = true;
        return *last_status;
      }

      if (strcmp(cmd->argv[0], "cd") == 0) {
        *last_status = run_builtin_cd(cmd->argv);
      } else {
        *last_status = run_external_command(cmd->argv);
      }
    }

    if (cmd->next_op == OP_SEQ) {
      should_run = true;
    } else if (cmd->next_op == OP_AND) {
      should_run = (*last_status == 0);
    } else if (cmd->next_op == OP_OR) {
      should_run = (*last_status != 0);
    }
  }

  return *last_status;
}

int vtsh_run(int argc, char** argv) {
  FILE* input = stdin;
  bool from_file = false;

  if (argc > 1) {
    input = fopen(argv[1], "r");
    if (input == NULL) {
      fprintf(stderr, "vtsh: %s: %s\n", argv[1], strerror(errno));
      return 127;
    }
    from_file = true;
  }

  char* line = NULL;
  size_t capacity = 0;
  bool interactive = !from_file && isatty(STDIN_FILENO);
  int last_status = 0;
  bool should_exit = false;

  while (!should_exit) {
    if (interactive) {
      printf("%s", vtsh_prompt());
      fflush(stdout);
    }

    ssize_t len = getline(&line, &capacity, input);
    if (len == -1) {
      if (interactive) {
        printf("\n");
      }
      break;
    }

    if (len > 0 && line[len - 1] == '\n') {
      line[len - 1] = '\0';
    }

    if (is_blank_line(line)) {
      continue;
    }

    if (from_file && line[0] == '#') {
      continue;
    }

    ExecutionPlan plan;
    if (!parse_line(line, &plan)) {
      last_status = 2;
      continue;
    }

    execute_plan(&plan, &last_status, &should_exit);
    free_execution_plan(&plan);
  }

  free(line);
  if (from_file) {
    fclose(input);
  }
  return last_status;
}



