#ifndef MYSHELL_PARSER_H
#define MYSHELL_PARSER_H

#include "common.h"

// Tokenizer: supports words with quotes; special operators: |, <, >, >>, 2>, 2>>, &
char **tokenize(const char *line, int *out_count);
void free_tokens(char **toks);

// Parse tokens into a pipeline; return 0 on success, -1 on syntax or OOM
int parse_pipeline(char **toks, int ntok, Pipeline *out);
void free_pipeline(Pipeline *pl);

#endif // MYSHELL_PARSER_H
