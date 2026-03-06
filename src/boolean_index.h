#ifndef BOOLEAN_INDEX_H
#define BOOLEAN_INDEX_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_TERM_LENGTH 256
#define MAX_POSTINGS_PER_TERM 1000000
#define MAX_TERMS 2000000

typedef struct {
    uint32_t* doc_ids;
    int capacity;
    int size;
    char term[MAX_TERM_LENGTH];
} PostingList;

typedef struct {
    char key[MAX_TERM_LENGTH];
    PostingList* value;
    int used;
} HashEntry;

struct SearchEngine;

typedef struct {
    HashEntry* entries;
    int capacity;
    int size;
    struct SearchEngine* engine;
} BooleanIndex;

#ifdef __cplusplus
extern "C" {
#endif

void boolean_index_init(BooleanIndex* index, int capacity);
void boolean_index_destroy(BooleanIndex* index);
void boolean_index_add_term(BooleanIndex* index, const char* term, uint32_t doc_id);
PostingList* boolean_index_get_postings(BooleanIndex* index, const char* term);
int boolean_index_term_count(BooleanIndex* index);
PostingList* postings_intersect(PostingList* a, PostingList* b);
PostingList* postings_union(PostingList* a, PostingList* b);
PostingList* create_posting_list(const char* term);
void free_posting_list(PostingList* list);
void print_posting_list(PostingList* list);
int boolean_index_save(BooleanIndex* index, const char* filename);
int boolean_index_load(BooleanIndex* index, const char* filename);

#ifdef __cplusplus
}
#endif

#endif