#include "russian_stemmer.h"
#include <string.h>
#include <stdbool.h>
#include <ctype.h>

static inline int utf8_char_len(unsigned char c) {
    if (c < 0x80) return 1;
    if ((c >> 5) == 0x06) return 2;
    if ((c >> 4) == 0x0E) return 3;
    if ((c >> 3) == 0x1E) return 4;
    return 1;
}

static int ends_with(const char* str, const char* suffix) {
    if (!str || !suffix) return 0;
    
    size_t str_len = strlen(str);
    size_t suf_len = strlen(suffix);
    
    if (suf_len > str_len) return 0;
    
    return memcmp(str + str_len - suf_len, suffix, suf_len) == 0;
}

static void remove_suffix(char* str, const char* suffix) {
    size_t str_len = strlen(str);
    size_t suf_len = strlen(suffix);
    
    if (suf_len <= str_len) {
        str[str_len - suf_len] = '\0';
    }
}

static void normalize_yo(char* str) {
    char* p = str;
    while (*p) {
        if (p[0] == (char)0xD0 && p[1] == (char)0x81) {
            p[0] = (char)0xD0;
            p[1] = (char)0x95;
        }
        else if (p[0] == (char)0xD1 && p[1] == (char)0x91) {
            p[0] = (char)0xD0;
            p[1] = (char)0xB5;
        }
        p += utf8_char_len((unsigned char)*p);
    }
}

static void to_lower_ascii(char* str) {
    for (int i = 0; str[i]; i++) {
        if (str[i] >= 'A' && str[i] <= 'Z') {
            str[i] = str[i] - 'A' + 'a';
        }
    }
}

static int utf8_strlen(const char* s) {
    int len = 0;
    while (*s) {
        len++;
        s += utf8_char_len((unsigned char)*s);
    }
    return len;
}

static int is_proper_noun(const char* word) {
    if (!word || !word[0]) return 0;
    
    unsigned char c1 = (unsigned char)word[0];
    unsigned char c2 = (unsigned char)word[1];
    
    if (c1 == 0xD0 && c2 >= 0x90 && c2 <= 0xAF) {
        return 1;
    }
    if (c1 == 0xD0 && c2 == 0x81) {
        return 1;
    }
    if (c1 >= 'A' && c1 <= 'Z') {
        return 1;
    }
    
    return 0;
}

static const char* ADJECTIVE_SUFFIXES[] = {
    "ый", "ий", "ой", "ая", "яя", "ое", "ее", "ые", "ие",
    "ого", "ему", "ому", "ым", "им", "ом", "ем",
    "ую", "юю", "ых", "их",
    NULL
};

static const char* SUFFIXES[] = {
    "ами", "ями", "иями", "ою", "ею", "ью",
    "ать", "ять", "ить", "еть", "уть", "ють",
    "ала", "яла", "ила", "ела",
    "али", "яли", "или", "ели",
    "ает", "яет", "ит", "ет",
    "ают", "яют", "ут", "ют",
    "ами", "ями", "ов", "ев", "ёв", "ей", "ий",
    "а", "я", "ы", "и", "у", "ю", "о", "е",
    NULL
};

typedef struct {
    const char* word;
    const char* stem;
} ExceptionRule;

static ExceptionRule EXCEPTIONS[] = {
    {"красивый", "красив"},
    {"умный", "умн"},
    {"великий", "велик"},
    {"русский", "русск"},
    {"хороший", "хорош"},
    {"плохой", "плох"},
    {"новый", "нов"},
    {"старый", "стар"},
    {"молодой", "молод"},
    {"высокий", "высок"},
    {"низкий", "низк"},
    {"широкий", "широк"},
    {"длинный", "длин"},
    {"короткий", "коротк"},
    {"тёплый", "тепл"},
    {"холодный", "холодн"},
    
    {"пушкин", "пушкин"},
    {"пушкина", "пушкин"},
    {"пушкину", "пушкин"},
    {"пушкиным", "пушкин"},
    {"пушкине", "пушкин"},
    
    {"толстой", "толстой"},
    {"толстого", "толстой"},
    {"толстому", "толстой"},
    {"толстым", "толстой"},
    {"толстом", "толстой"},
    
    {"лермонтов", "лермонтов"},
    {"лермонтова", "лермонтов"},
    {"лермонтову", "лермонтов"},
    {"лермонтовым", "лермонтов"},
    {"лермонтове", "лермонтов"},
    
    {"достоевский", "достоевский"},
    {"достоевского", "достоевский"},
    {"достоевскому", "достоевский"},
    {"достоевским", "достоевский"},
    {"достоевском", "достоевский"},
    
    {"гоголь", "гоголь"},
    {"гоголя", "гоголь"},
    {"гоголю", "гоголь"},
    {"гоголем", "гоголь"},
    
    {"чехов", "чехов"},
    {"чехова", "чехов"},
    {"чехову", "чехов"},
    {"чеховым", "чехов"},
    
    {"человек", "человек"},
    {"человека", "человек"},
    {"человеку", "человек"},
    {"человеком", "человек"},
    {"человеке", "человек"},
    
    {"люди", "люд"},
    {"людей", "люд"},
    {"людям", "люд"},
    {"людьми", "люд"},
    {"людях", "люд"},
    
    {"ребенок", "ребенок"},
    {"ребенка", "ребенок"},
    {"ребенку", "ребенок"},
    {"ребенком", "ребенок"},
    {"ребенке", "ребенок"},
    
    {"время", "врем"},
    {"времени", "врем"},
    {"временем", "врем"},
    
    {"жизнь", "жизн"},
    {"жизни", "жизн"},
    {"жизнью", "жизн"},
    
    {"любовь", "любов"},
    {"любви", "любов"},
    {"любовью", "любов"},
    
    {"история", "истор"},
    {"истории", "истор"},
    {"историю", "истор"},
    {"историей", "истор"},
    
    {"поэзия", "поэз"},
    {"поэзии", "поэз"},
    {"поэзию", "поэз"},
    {"поэзией", "поэз"},
    
    {"делать", "дела"},
    {"делаю", "дела"},
    {"делаешь", "дела"},
    {"делает", "дела"},
    {"делаем", "дела"},
    {"делаете", "дела"},
    {"делают", "дела"},
    {"делал", "дела"},
    {"делала", "дела"},
    {"делали", "дела"},
    
    {"писать", "писа"},
    {"пишу", "пис"},
    {"пишешь", "пис"},
    {"пишет", "пис"},
    {"пишем", "пис"},
    {"пишете", "пис"},
    {"пишут", "пис"},
    {"писал", "писа"},
    {"писала", "писа"},
    {"писали", "писа"},
    
    {"читать", "чита"},
    {"читаю", "чита"},
    {"читаешь", "чита"},
    {"читает", "чита"},
    {"читаем", "чита"},
    {"читаете", "чита"},
    {"читают", "чита"},
    {"читал", "чита"},
    {"читала", "чита"},
    {"читали", "чита"},
    
    {NULL, NULL}
};

const char* stem_russian(const char* word, char* output) {
    if (!word || !output || word[0] == '\0') {
        output[0] = '\0';
        return output;
    }
    
    char buffer[MAX_WORD_LENGTH];
    strncpy(buffer, word, MAX_WORD_LENGTH - 1);
    buffer[MAX_WORD_LENGTH - 1] = '\0';
    
    int proper = is_proper_noun(buffer);
    
    normalize_yo(buffer);
    
    if (proper) {
        strcpy(output, buffer);
        return output;
    }
    
    char lower_buf[MAX_WORD_LENGTH];
    strcpy(lower_buf, buffer);
    to_lower_ascii(lower_buf);
    
    for (int i = 0; EXCEPTIONS[i].word != NULL; i++) {
        if (strcmp(lower_buf, EXCEPTIONS[i].word) == 0) {
            strcpy(output, EXCEPTIONS[i].stem);
            return output;
        }
    }
    
    if (utf8_strlen(lower_buf) < 4) {
        strcpy(output, lower_buf);
        return output;
    }
    
    for (int i = 0; ADJECTIVE_SUFFIXES[i] != NULL; i++) {
        if (ends_with(lower_buf, ADJECTIVE_SUFFIXES[i])) {
            int suf_len_chars = utf8_strlen(ADJECTIVE_SUFFIXES[i]);
            int word_len_chars = utf8_strlen(lower_buf);
            
            if (word_len_chars - suf_len_chars >= 3) {
                remove_suffix(lower_buf, ADJECTIVE_SUFFIXES[i]);
                break;
            }
        }
    }
    
    for (int i = 0; SUFFIXES[i] != NULL; i++) {
        if (ends_with(lower_buf, SUFFIXES[i])) {
            int suf_len_chars = utf8_strlen(SUFFIXES[i]);
            int word_len_chars = utf8_strlen(lower_buf);
            
            if (word_len_chars - suf_len_chars >= 3) {
                remove_suffix(lower_buf, SUFFIXES[i]);
                break;
            }
        }
    }
    
    strcpy(output, lower_buf);
    return output;
}