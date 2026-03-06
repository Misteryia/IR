#ifndef TOKENIZER_H
#define TOKENIZER_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int keep_hyphens;
    int min_token_length;
    int convert_to_lower;
    int include_numbers;
} TokenizerConfig;

void tokenizer_config_init(TokenizerConfig* config);

typedef void (*token_callback)(const char* token, size_t length, void* user_data);

void tokenize_text(
    const char* text,
    const TokenizerConfig* config,
    token_callback callback,
    void* user_data
);

#ifdef __cplusplus
}
#endif

#endif