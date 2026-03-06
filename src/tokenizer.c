#include "tokenizer.h"
#include <string.h>
#include <stdint.h>
#include <ctype.h>
#include <stdio.h>

static int utf8_char_len(unsigned char c) {
    if (c < 0x80) return 1;
    if ((c >> 5) == 0x06) return 2;
    if ((c >> 4) == 0x0E) return 3;
    if ((c >> 3) == 0x1E) return 4;
    return 1;
}

void tokenizer_config_init(TokenizerConfig* config) {
    if (config) {
        config->keep_hyphens = 1;
        config->min_token_length = 2;
        config->convert_to_lower = 1;
        config->include_numbers = 1;
    }
}

int is_russian_letter(const unsigned char* utf8_char) {
    if (!utf8_char) return 0;
    
    if (utf8_char[0] == 0xD0) {
        if (utf8_char[1] >= 0x90 && utf8_char[1] <= 0xBF) return 1;
        if (utf8_char[1] == 0x81) return 1;
    }
    else if (utf8_char[0] == 0xD1) {
        if (utf8_char[1] >= 0x80 && utf8_char[1] <= 0x8F) return 1;
        if (utf8_char[1] == 0x91) return 1;
    }
    
    return 0;
}

int is_digit(const unsigned char* utf8_char) {
    if (!utf8_char) return 0;
    
    if (utf8_char[0] >= '0' && utf8_char[0] <= '9') return 1;
    
    return 0;
}

static unsigned char ascii_to_lower(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A' + 'a';
    return c;
}

static int is_word_char(const unsigned char* utf8_char) {
    if (!utf8_char) return 0;
    
    if (utf8_char[0] < 0x80) {
        if (isalnum(utf8_char[0])) return 1;
        return 0;
    }
    
    return is_russian_letter(utf8_char);
}

static int is_hyphen(unsigned char c) {
    return c == '-';
}

typedef struct {
    char buffer[512];
    int length;
    int has_hyphen;
} TokenBuffer;

static void token_buffer_reset(TokenBuffer* buf) {
    buf->length = 0;
    buf->has_hyphen = 0;
    memset(buf->buffer, 0, sizeof(buf->buffer));
}

static void token_buffer_add(TokenBuffer* buf, const unsigned char* utf8_char, int char_len) {
    if (buf->length + char_len < (int)sizeof(buf->buffer) - 1) {
        for (int i = 0; i < char_len; i++) {
            buf->buffer[buf->length++] = utf8_char[i];
        }
    }
}

static void token_to_lower(TokenBuffer* buf) {
    for (int i = 0; i < buf->length; ) {
        unsigned char c = (unsigned char)buf->buffer[i];
        
        if (c < 0x80) {
            buf->buffer[i] = (char)ascii_to_lower(c);
            i++;
        }
        else if (c == 0xD0) {
            if (i + 1 < buf->length) {
                unsigned char c2 = (unsigned char)buf->buffer[i+1];
                
                if (c2 >= 0x90 && c2 <= 0xBF) {
                    if (c2 >= 0x90 && c2 <= 0x9F) {
                        buf->buffer[i+1] = c2 + 0x20;
                    }
                    else if (c2 >= 0xA0 && c2 <= 0xAF) {
                        buf->buffer[i] = 0xD1;
                        buf->buffer[i+1] = c2 - 0x20;
                    }
                    else if (c2 >= 0xB0 && c2 <= 0xBF) {
                    }
                }
                else if (c2 == 0x81) {
                    buf->buffer[i] = 0xD1;
                    buf->buffer[i+1] = 0x91;
                }
            }
            i += 2;
        }
        else if (c == 0xD1) {
            i += 2;
        }
        else {
            i += utf8_char_len(c);
        }
    }
}

static int token_length_in_chars(const TokenBuffer* buf) {
    int chars = 0;
    int i = 0;
    
    while (i < buf->length) {
        unsigned char c = (unsigned char)buf->buffer[i];
        i += utf8_char_len(c);
        chars++;
    }
    
    return chars;
}

void tokenize_text(
    const char* text,
    const TokenizerConfig* config,
    token_callback callback,
    void* user_data
) {
    if (!text || !config || !callback) return;
    
    const unsigned char* ptr = (const unsigned char*)text;
    const unsigned char* token_start = NULL;
    int token_has_hyphen = 0;
    
    while (*ptr) {
        int char_len = utf8_char_len(*ptr);
        
        if (char_len == 1 && *ptr == '-') {
            if (token_start && config->keep_hyphens) {
                token_has_hyphen = 1;
                ptr++;
            } else {
                if (token_start) {
                    int token_len = (const char*)ptr - (const char*)token_start;
                    int meaningful_chars = 0;
                    
                    const unsigned char* p = token_start;
                    while (p < ptr) {
                        int l = utf8_char_len(*p);
                        if (*p != '-') meaningful_chars++;
                        p += l;
                    }
                    
                    if (meaningful_chars >= config->min_token_length) {
                        callback((const char*)token_start, token_len, user_data);
                    }
                    
                    token_start = NULL;
                    token_has_hyphen = 0;
                }
                ptr++;
            }
        }
        else if (is_word_char(ptr)) {
            if (!token_start) {
                token_start = ptr;
                token_has_hyphen = 0;
            }
            ptr += char_len;
        }
        else {
            if (token_start) {
                int token_len = (const char*)ptr - (const char*)token_start;
                int meaningful_chars = 0;
                
                const unsigned char* p = token_start;
                while (p < ptr) {
                    int l = utf8_char_len(*p);
                    if (*p != '-') meaningful_chars++;
                    p += l;
                }
                
                if (meaningful_chars >= config->min_token_length) {
                    callback((const char*)token_start, token_len, user_data);
                }
                
                token_start = NULL;
                token_has_hyphen = 0;
            }
            ptr += char_len;
        }
    }
    
    if (token_start) {
        int token_len = (const char*)ptr - (const char*)token_start;
        int meaningful_chars = 0;
        
        const unsigned char* p = token_start;
        while (p < ptr) {
            int l = utf8_char_len(*p);
            if (*p != '-') meaningful_chars++;
            p += l;
        }
        
        if (meaningful_chars >= config->min_token_length) {
            callback((const char*)token_start, token_len, user_data);
        }
    }
}