#include "boolean_index.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned long hash_string(const char* str, int table_size) {
    unsigned long hash = 5381;
    int c;
    
    while ((c = *str++)) {
        hash = ((hash << 5) + hash) + c;
    }
    
    return hash % table_size;
}

PostingList* create_posting_list(const char* term) {
    PostingList* list = (PostingList*)malloc(sizeof(PostingList));
    if (!list) return NULL;
    
    list->capacity = 64;
    list->size = 0;
    list->doc_ids = (uint32_t*)malloc(sizeof(uint32_t) * list->capacity);
    
    if (!list->doc_ids) {
        free(list);
        return NULL;
    }
    
    strncpy(list->term, term, MAX_TERM_LENGTH - 1);
    list->term[MAX_TERM_LENGTH - 1] = '\0';
    
    return list;
}

void free_posting_list(PostingList* list) {
    if (list) {
        if (list->doc_ids) {
            free(list->doc_ids);
        }
        free(list);
    }
}

void boolean_index_init(BooleanIndex* index, int capacity) {
    if (!index) return;
    
    index->capacity = capacity;
    index->size = 0;
    index->entries = (HashEntry*)calloc(capacity, sizeof(HashEntry));
    
    if (!index->entries) {
        index->capacity = 0;
    }
}

void boolean_index_destroy(BooleanIndex* index) {
    if (!index || !index->entries) return;
    
    for (int i = 0; i < index->capacity; i++) {
        if (index->entries[i].used) {
            free_posting_list(index->entries[i].value);
        }
    }
    
    free(index->entries);
    index->entries = NULL;
    index->capacity = 0;
    index->size = 0;
}

static inline int fast_strcmp(const char* a, const char* b) {
    if (*a != *b) return 1;
    return strcmp(a, b);
}

void boolean_index_add_term(BooleanIndex* index, const char* term, uint32_t doc_id) {
    if (!index || !term || !index->entries) return;
    
    if (index->size > index->capacity * 0.7) {
        int old_capacity = index->capacity;
        HashEntry* old_entries = index->entries;
        
        int new_capacity = old_capacity * 2;
        HashEntry* new_entries = (HashEntry*)calloc(new_capacity, sizeof(HashEntry));
        
        if (new_entries) {
            for (int i = 0; i < old_capacity; i++) {
                if (old_entries[i].used) {
                    unsigned long hash = hash_string(old_entries[i].key, new_capacity);
                    
                    while (new_entries[hash].used) {
                        hash = (hash + 1) % new_capacity;
                    }
                    
                    new_entries[hash] = old_entries[i];
                }
            }
            
            index->entries = new_entries;
            index->capacity = new_capacity;
            free(old_entries);
            
            printf("📊 Индекс расширен до %d терминов\n", new_capacity);
        }
    }
    
    unsigned long hash = hash_string(term, index->capacity);
    int original_hash = (int)hash;
    int probe_count = 0;
    const int MAX_PROBES = 100;
    
    while (probe_count++ < MAX_PROBES) {
        HashEntry* entry = &index->entries[hash];
        
        if (!entry->used) {
            PostingList* list = create_posting_list(term);
            if (!list) return;
            
            if (list->size < list->capacity) {
                list->doc_ids[list->size++] = doc_id;
            }
            
            strncpy(entry->key, term, MAX_TERM_LENGTH - 1);
            entry->key[MAX_TERM_LENGTH - 1] = '\0';
            entry->value = list;
            entry->used = 1;
            index->size++;
            return;
        }
        
        if (fast_strcmp(entry->key, term) == 0) {
            PostingList* list = entry->value;
            
            if (list->size > 0 && list->doc_ids[list->size - 1] == doc_id) {
                return;
            }
            
            if (list->size >= list->capacity) {
                int new_capacity = list->capacity * 2;
                uint32_t* new_ids = (uint32_t*)realloc(list->doc_ids, 
                                                       sizeof(uint32_t) * new_capacity);
                if (!new_ids) return;
                list->doc_ids = new_ids;
                list->capacity = new_capacity;
            }
            
            list->doc_ids[list->size++] = doc_id;
            return;
        }
        
        hash = (hash + 1) % index->capacity;
        
        if ((int)hash == original_hash) {
            return;
        }
    }
}

PostingList* boolean_index_get_postings(BooleanIndex* index, const char* term) {
    if (!index || !index->entries || !term) return NULL;
    
    unsigned long hash = hash_string(term, index->capacity);
    int original_hash = (int)hash;
    int probe_count = 0;
    const int MAX_PROBES = 100;
    
    while (probe_count++ < MAX_PROBES && index->entries[hash].used) {
        if (fast_strcmp(index->entries[hash].key, term) == 0) {
            return index->entries[hash].value;
        }
        
        hash = (hash + 1) % index->capacity;
        
        if ((int)hash == original_hash) {
            break;
        }
    }
    
    return NULL;
}

int boolean_index_term_count(BooleanIndex* index) {
    return index ? index->size : 0;
}

PostingList* postings_intersect(PostingList* a, PostingList* b) {
    if (!a || !b || a->size == 0 || b->size == 0) {
        return NULL;
    }
    
    PostingList* smaller = a->size < b->size ? a : b;
    PostingList* larger = a->size < b->size ? b : a;
    
    PostingList* result = create_posting_list("intersection");
    if (!result) return NULL;
    
    int i = 0, j = 0;
    int last_added = -1;
    
    while (i < smaller->size && j < larger->size) {
        uint32_t doc_small = smaller->doc_ids[i];
        uint32_t doc_large = larger->doc_ids[j];
        
        if (doc_small == doc_large) {
            if (result->size >= result->capacity) {
                int new_capacity = result->capacity * 2;
                uint32_t* new_ids = (uint32_t*)realloc(result->doc_ids, 
                                                       sizeof(uint32_t) * new_capacity);
                if (!new_ids) {
                    free_posting_list(result);
                    return NULL;
                }
                result->doc_ids = new_ids;
                result->capacity = new_capacity;
            }
            
            result->doc_ids[result->size++] = doc_small;
            i++;
            j++;
        }
        else if (doc_small < doc_large) {
            i++;
        }
        else {
            j++;
        }
    }
    
    return result;
}

PostingList* postings_union(PostingList* a, PostingList* b) {
    if (!a && !b) return NULL;
    if (!a) return b;
    if (!b) return a;
    
    PostingList* result = create_posting_list("union");
    if (!result) return NULL;
    
    int i = 0, j = 0;
    
    while (i < a->size && j < b->size) {
        if (result->size >= result->capacity) {
            int new_capacity = result->capacity * 2;
            uint32_t* new_ids = (uint32_t*)realloc(result->doc_ids, 
                                                   sizeof(uint32_t) * new_capacity);
            if (!new_ids) {
                free_posting_list(result);
                return NULL;
            }
            result->doc_ids = new_ids;
            result->capacity = new_capacity;
        }
        
        uint32_t doc_a = a->doc_ids[i];
        uint32_t doc_b = b->doc_ids[j];
        
        if (doc_a == doc_b) {
            result->doc_ids[result->size++] = doc_a;
            i++;
            j++;
        }
        else if (doc_a < doc_b) {
            result->doc_ids[result->size++] = doc_a;
            i++;
        }
        else {
            result->doc_ids[result->size++] = doc_b;
            j++;
        }
    }
    
    while (i < a->size) {
        if (result->size >= result->capacity) {
            int new_capacity = result->capacity * 2;
            uint32_t* new_ids = (uint32_t*)realloc(result->doc_ids, 
                                                   sizeof(uint32_t) * new_capacity);
            if (!new_ids) {
                free_posting_list(result);
                return NULL;
            }
            result->doc_ids = new_ids;
            result->capacity = new_capacity;
        }
        result->doc_ids[result->size++] = a->doc_ids[i++];
    }
    
    while (j < b->size) {
        if (result->size >= result->capacity) {
            int new_capacity = result->capacity * 2;
            uint32_t* new_ids = (uint32_t*)realloc(result->doc_ids, 
                                                   sizeof(uint32_t) * new_capacity);
            if (!new_ids) {
                free_posting_list(result);
                return NULL;
            }
            result->doc_ids = new_ids;
            result->capacity = new_capacity;
        }
        result->doc_ids[result->size++] = b->doc_ids[j++];
    }
    
    return result;
}

void print_posting_list(PostingList* list) {
    if (!list) {
        printf("(null)\n");
        return;
    }
    
    printf("Постинг-лист для '%s': [", list->term);
    for (int i = 0; i < list->size && i < 20; i++) {
        if (i > 0) printf(", ");
        printf("%u", list->doc_ids[i]);
    }
    if (list->size > 20) printf(", ...");
    printf("] (size=%d, capacity=%d)\n", list->size, list->capacity);
}

int boolean_index_save(BooleanIndex* index, const char* filename) {
    if (!index || !filename) return -1;
    
    printf("  сохранение индекса (%d терминов)...\n", index->size);
    
    FILE* f = fopen(filename, "wb");
    if (!f) {
        printf("  ошибка создания файла %s\n", filename);
        return -1;
    }
    
    fwrite(&index->capacity, sizeof(int), 1, f);
    fwrite(&index->size, sizeof(int), 1, f);
    
    int saved = 0;
    
    for (int i = 0; i < index->capacity; i++) {
        fwrite(&index->entries[i].used, sizeof(int), 1, f);
        
        if (index->entries[i].used) {
            int key_len = strlen(index->entries[i].key) + 1;
            fwrite(&key_len, sizeof(int), 1, f);
            fwrite(index->entries[i].key, 1, key_len, f);
            
            PostingList* list = index->entries[i].value;
            fwrite(&list->capacity, sizeof(int), 1, f);
            fwrite(&list->size, sizeof(int), 1, f);
            fwrite(list->term, 1, MAX_TERM_LENGTH, f);
            fwrite(list->doc_ids, sizeof(uint32_t), list->size, f);
            
            saved++;
            if (saved % 10000 == 0) {
                printf("\r  сохранено %d терминов...", saved);
                fflush(stdout);
            }
        }
    }
    
    fclose(f);
    printf("\r  сохранено %d терминов\n", saved);
    return 0;
}

int boolean_index_load(BooleanIndex* index, const char* filename) {
    if (!index || !filename) return -1;
    
    printf("  загрузка индекса из %s...\n", filename);
    
    FILE* f = fopen(filename, "rb");
    if (!f) {
        printf("  файл %s не найден\n", filename);
        return -1;
    }
    
    boolean_index_destroy(index);
    
    int capacity, size;
    if (fread(&capacity, sizeof(int), 1, f) != 1) {
        fclose(f);
        return -1;
    }
    if (fread(&size, sizeof(int), 1, f) != 1) {
        fclose(f);
        return -1;
    }
    
    boolean_index_init(index, capacity);
    
    int loaded = 0;
    
    for (int i = 0; i < capacity; i++) {
        int used;
        if (fread(&used, sizeof(int), 1, f) != 1) {
            break;
        }
        
        if (used) {
            int key_len;
            if (fread(&key_len, sizeof(int), 1, f) != 1) break;
            
            char* key = (char*)malloc(key_len);
            if (!key) break;
            
            if (fread(key, 1, key_len, f) != (size_t)key_len) {
                free(key);
                break;
            }
            
            PostingList* list = (PostingList*)malloc(sizeof(PostingList));
            if (!list) {
                free(key);
                break;
            }
            
            if (fread(&list->capacity, sizeof(int), 1, f) != 1 ||
                fread(&list->size, sizeof(int), 1, f) != 1 ||
                fread(list->term, 1, MAX_TERM_LENGTH, f) != MAX_TERM_LENGTH) {
                free(key);
                free(list);
                break;
            }
            
            list->doc_ids = (uint32_t*)malloc(sizeof(uint32_t) * list->capacity);
            if (!list->doc_ids) {
                free(key);
                free(list);
                break;
            }
            
            if (fread(list->doc_ids, sizeof(uint32_t), list->size, f) != (size_t)list->size) {
                free(key);
                free(list->doc_ids);
                free(list);
                break;
            }
            
            index->entries[i].used = 1;
            strncpy(index->entries[i].key, key, MAX_TERM_LENGTH - 1);
            index->entries[i].key[MAX_TERM_LENGTH - 1] = '\0';
            index->entries[i].value = list;
            
            free(key);
            loaded++;
            
            if (loaded % 10000 == 0) {
                printf("\r  загружено %d терминов...", loaded);
                fflush(stdout);
            }
        }
    }
    
    index->size = size;
    
    fclose(f);
    printf("\r  загружено %d терминов\n", loaded);
    return 0;
}