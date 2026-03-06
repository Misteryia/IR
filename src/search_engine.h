#ifndef SEARCH_ENGINE_H
#define SEARCH_ENGINE_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "boolean_index.h"
#include "tokenizer.h"

#define MAX_TERMS_PER_DOC 10000

typedef struct {
    char mongo_id[32];
    char title[512];
    char source[64];
    char url[1024];
    int total_terms;
    int unique_terms;
} DocumentMeta;

typedef struct {
    uint32_t doc_id;
    DocumentMeta meta;
    char snippet[512];
    float relevance_score;
} SearchResult;

typedef struct {
    TokenizerConfig tokenizer_cfg;
    int max_results;
    int snippet_length;
    int use_tfidf;
    float title_boost;
} SearchEngineConfig;

typedef struct SearchEngine {
    BooleanIndex index;
    DocumentMeta* documents;
    int doc_count;
    int doc_capacity;
    SearchEngineConfig config;
    void* mongo_loader;
} SearchEngine;

#ifdef __cplusplus
extern "C" {
#endif

void search_engine_config_init(SearchEngineConfig* config);
void search_engine_init(SearchEngine* engine, SearchEngineConfig* config, void* mongo_loader);
void search_engine_destroy(SearchEngine* engine);
int search_engine_build_index(SearchEngine* engine, const char* db_uri, 
                              const char* db_name, const char* collection, int limit);
SearchResult* search_engine_find(SearchEngine* engine, const char* query, int* result_count);
char* search_engine_get_snippet(SearchEngine* engine, uint32_t doc_id, char* buffer, int buf_size);
void search_engine_free_results(SearchResult* results, int count);
int search_engine_doc_count(SearchEngine* engine);
int search_engine_term_count(SearchEngine* engine);
int search_engine_save_index(SearchEngine* engine, const char* filename);
int search_engine_load_index(SearchEngine* engine, const char* filename, void* mongo_loader);

#ifdef __cplusplus
}
#endif

#endif