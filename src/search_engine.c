#include "search_engine.h"
#include "russian_stemmer.h"
#include "mongo_bridge.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <ctype.h>
#include <math.h>

#define INITIAL_DOC_CAPACITY 1000
#define MAX_QUERY_TOKENS 100
#define MAX_TOKEN_LENGTH 256
#define BATCH_SIZE 100
#define TITLE_BONUS 10.0f

typedef struct {
    uint32_t doc_id;
    float score;
} RankedDocument;

typedef struct {
    BooleanIndex* index;
    uint32_t doc_id;
    char term_buffer[MAX_TOKEN_LENGTH];
    char stem_buffer[MAX_TOKEN_LENGTH];
    int term_count;
    int stem_count;
} IndexingContext;

typedef struct {
    char* tokens[MAX_QUERY_TOKENS];
    int token_count;
} QueryTokens;

static int ensure_document_capacity(SearchEngine* engine) {
    if (!engine) return -1;
    
    if (engine->doc_count >= engine->doc_capacity) {
        int new_capacity = engine->doc_capacity * 2;
        if (new_capacity < INITIAL_DOC_CAPACITY) new_capacity = INITIAL_DOC_CAPACITY;
        
        DocumentMeta* new_docs = (DocumentMeta*)realloc(engine->documents, 
                                                         sizeof(DocumentMeta) * new_capacity);
        if (!new_docs) {
            fprintf(stderr, "\nОшибка: не удалось расширить массив документов до %d\n", new_capacity);
            return -1;
        }
        
        engine->documents = new_docs;
        engine->doc_capacity = new_capacity;
        
        int start = engine->doc_count;
        for (int i = start; i < new_capacity; i++) {
            memset(&engine->documents[i], 0, sizeof(DocumentMeta));
        }
    }
    
    return 0;
}

static int add_document_meta(SearchEngine* engine, const char* mongo_id, 
                             const char* title, const char* source, const char* url) {
    if (!engine || !mongo_id) return -1;
    
    if (ensure_document_capacity(engine) != 0) {
        return -1;
    }
    
    if (!engine->documents) {
        return -1;
    }
    
    DocumentMeta* doc = &engine->documents[engine->doc_count];
    
    strncpy(doc->mongo_id, mongo_id, sizeof(doc->mongo_id) - 1);
    doc->mongo_id[sizeof(doc->mongo_id) - 1] = '\0';
    
    if (title && title[0] != '\0') {
        strncpy(doc->title, title, sizeof(doc->title) - 1);
        doc->title[sizeof(doc->title) - 1] = '\0';
    } else {
        doc->title[0] = '\0';
    }
    
    if (source && source[0] != '\0') {
        strncpy(doc->source, source, sizeof(doc->source) - 1);
        doc->source[sizeof(doc->source) - 1] = '\0';
    } else {
        strncpy(doc->source, "unknown", sizeof(doc->source) - 1);
    }
    
    if (url && url[0] != '\0') {
        strncpy(doc->url, url, sizeof(doc->url) - 1);
        doc->url[sizeof(doc->url) - 1] = '\0';
    } else {
        doc->url[0] = '\0';
    }
    
    doc->total_terms = 0;
    doc->unique_terms = 0;
    
    engine->doc_count++;
    return engine->doc_count - 1;
}

static void index_token_callback(const char* token, size_t length, void* user_data) {
    if (!token || !user_data || length < 2) return;
    
    IndexingContext* ctx = (IndexingContext*)user_data;
    if (!ctx->index) return;
    
    if (length >= MAX_TOKEN_LENGTH) length = MAX_TOKEN_LENGTH - 1;
    memcpy(ctx->term_buffer, token, length);
    ctx->term_buffer[length] = '\0';
    
    boolean_index_add_term(ctx->index, ctx->term_buffer, ctx->doc_id);
    ctx->term_count++;
    
    if (length > 6) {
        stem_russian(ctx->term_buffer, ctx->stem_buffer);
        if (ctx->stem_buffer[0] != '\0' && strcmp(ctx->term_buffer, ctx->stem_buffer) != 0) {
            boolean_index_add_term(ctx->index, ctx->stem_buffer, ctx->doc_id);
            ctx->stem_count++;
        }
    }
}

static void query_token_callback(const char* token, size_t length, void* user_data) {
    QueryTokens* qt = (QueryTokens*)user_data;
    if (!qt) return;
    
    if (qt->token_count >= MAX_QUERY_TOKENS) return;
    
    char* token_copy = (char*)malloc(length + 1);
    if (!token_copy) return;
    
    memcpy(token_copy, token, length);
    token_copy[length] = '\0';
    
    for (int i = 0; token_copy[i]; i++) {
        token_copy[i] = tolower(token_copy[i]);
    }
    
    qt->tokens[qt->token_count++] = token_copy;
}

static void print_progress(int current, int total, const char* phase) {
    int percent = (current * 100) / total;
    printf("\r%s: %d/%d (%d%%)", phase, current, total, percent);
    fflush(stdout);
}

static int compare_ranked_docs(const void* a, const void* b) {
    RankedDocument* da = (RankedDocument*)a;
    RankedDocument* db = (RankedDocument*)b;
    
    if (db->score > da->score) return 1;
    if (db->score < da->score) return -1;
    return 0;
}

static float compute_relevance(SearchEngine* engine, uint32_t doc_id, 
                               const char* query_tokens[], int token_count) {
    if (!engine || doc_id >= engine->doc_count) return 0.0f;
    
    DocumentMeta* doc = &engine->documents[doc_id];
    float score = 0.0f;
    
    for (int i = 0; i < token_count; i++) {
        const char* term = query_tokens[i];
        if (!term) continue;
        
        if (doc->title[0] && strstr(doc->title, term)) {
            score += TITLE_BONUS;
        }
        
        PostingList* list = boolean_index_get_postings(&engine->index, term);
        if (!list) {
            char stemmed[MAX_TOKEN_LENGTH];
            stem_russian(term, stemmed);
            if (strcmp(term, stemmed) != 0) {
                list = boolean_index_get_postings(&engine->index, stemmed);
            }
        }
        
        if (list) {
            for (int j = 0; j < list->size; j++) {
                if (list->doc_ids[j] == doc_id) {
                    score += 1.0f;
                    break;
                }
            }
        }
    }
    
    return score;
}

void search_engine_config_init(SearchEngineConfig* config) {
    if (config) {
        tokenizer_config_init(&config->tokenizer_cfg);
        config->max_results = 100;
        config->snippet_length = 200;
    }
}

void search_engine_init(SearchEngine* engine, SearchEngineConfig* config, void* mongo_loader) {
    if (!engine) return;
    
    memset(engine, 0, sizeof(SearchEngine));
    
    boolean_index_init(&engine->index, 1000000);
    
    engine->doc_count = 0;
    engine->doc_capacity = INITIAL_DOC_CAPACITY;
    engine->documents = (DocumentMeta*)malloc(sizeof(DocumentMeta) * engine->doc_capacity);
    
    if (!engine->documents) {
        fprintf(stderr, "Ошибка: не удалось выделить память для документов\n");
        engine->doc_capacity = 0;
        return;
    }
    
    memset(engine->documents, 0, sizeof(DocumentMeta) * engine->doc_capacity);
    
    if (config) {
        engine->config = *config;
    } else {
        search_engine_config_init(&engine->config);
    }
    
    engine->mongo_loader = mongo_loader;
}

void search_engine_destroy(SearchEngine* engine) {
    if (!engine) return;
    
    boolean_index_destroy(&engine->index);
    
    if (engine->documents) {
        free(engine->documents);
        engine->documents = NULL;
    }
    
    engine->doc_count = 0;
    engine->doc_capacity = 0;
}

int search_engine_build_index(SearchEngine* engine, const char* db_uri, 
                              const char* db_name, const char* collection, int limit) {
    if (!engine) return -1;
    
    clock_t start_time = clock();
    
    printf("\nПОСТРОЕНИЕ ИНДЕКСА\n");
    printf("========================================\n");
    
    printf("Подключение к MongoDB...\n");
    MongoLoaderHandle mongo = mongo_connect(db_uri, db_name, collection);
    if (!mongo || !mongo_is_connected(mongo)) {
        printf("Ошибка подключения к MongoDB\n");
        return -1;
    }
    
    int total_docs = mongo_get_document_count(mongo);
    printf("  Найдено документов: %d\n", total_docs);
    
    if (total_docs == 0) {
        printf("Нет документов для индексации\n");
        mongo_disconnect(mongo);
        return -1;
    }
    
    if (limit > 0 && limit < total_docs) {
        total_docs = limit;
    }
    
    printf("Загрузка документов...\n");
    
    MongoDocument* docs = (MongoDocument*)malloc(sizeof(MongoDocument) * total_docs);
    if (!docs) {
        printf("Ошибка выделения памяти\n");
        mongo_disconnect(mongo);
        return -1;
    }
    memset(docs, 0, sizeof(MongoDocument) * total_docs);
    
    int loaded = mongo_fetch_all_documents(mongo, docs, total_docs);
    printf("  Загружено документов: %d\n", loaded);
    
    if (loaded == 0) {
        printf("Не удалось загрузить документы\n");
        free(docs);
        mongo_disconnect(mongo);
        return -1;
    }
    
    printf("Добавление метаданных...\n");
    
    int success_count = 0;
    int error_count = 0;
    
    for (int i = 0; i < loaded; i++) {
        int doc_id = add_document_meta(engine, docs[i].id, docs[i].title, 
                                       docs[i].source, docs[i].url);
        if (doc_id >= 0) {
            success_count++;
        } else {
            error_count++;
        }
        
        if ((i + 1) % 1000 == 0 || i + 1 == loaded) {
            printf("\r  Прогресс: %d/%d (успешно: %d, ошибок: %d)", 
                   i + 1, loaded, success_count, error_count);
            fflush(stdout);
        }
    }
    printf("\n");
    
    if (success_count == 0) {
        printf("Не удалось добавить ни одного документа\n");
        free(docs);
        mongo_disconnect(mongo);
        return -1;
    }
    
    printf("Индексация текста...\n");
    
    IndexingContext ctx;
    memset(&ctx, 0, sizeof(IndexingContext));
    ctx.index = &engine->index;
    ctx.term_count = 0;
    ctx.stem_count = 0;
    
    for (int i = 0; i < success_count; i++) {
        if (i < loaded && docs[i].text[0] != '\0') {
            ctx.doc_id = i;
            tokenize_text(docs[i].text, &engine->config.tokenizer_cfg, 
                         index_token_callback, &ctx);
        }
        
        if ((i + 1) % 100 == 0 || i + 1 == success_count) {
            print_progress(i + 1, success_count, "  прогресc");
        }
    }
    printf("\n");
    
    printf("Завершение...\n");
    free(docs);
    mongo_disconnect(mongo);
    
    double elapsed = (double)(clock() - start_time) / CLOCKS_PER_SEC;
    
    printf("\nИТОГОВАЯ СТАТИСТИКА\n");
    printf("========================================\n");
    printf("Документов: %d\n", engine->doc_count);
    printf("Уникальных терминов: %d\n", boolean_index_term_count(&engine->index));
    printf("Время: %.1f секунд\n", elapsed);
    printf("========================================\n");
    
    return 0;
}

SearchResult* search_engine_find(SearchEngine* engine, const char* query, int* result_count) {
    if (!engine || !query || !result_count) return NULL;
    
    *result_count = 0;
    
    if (engine->doc_count == 0) {
        printf("\nИндекс пуст. Сначала постройте индекс.\n");
        return NULL;
    }
    
    QueryTokens qt;
    memset(&qt, 0, sizeof(QueryTokens));
    
    tokenize_text(query, &engine->config.tokenizer_cfg, query_token_callback, &qt);
    
    if (qt.token_count == 0) {
        return NULL;
    }
    
    printf("\nПоиск: '%s'\n", query);
    printf("  токены: ");
    for (int i = 0; i < qt.token_count; i++) {
        if (qt.tokens[i]) {
            printf("%s ", qt.tokens[i]);
        }
    }
    printf("\n");
    
    PostingList* intersection = NULL;
    int first = 1;
    
    for (int i = 0; i < qt.token_count; i++) {
        if (!qt.tokens[i]) continue;
        
        PostingList* list = boolean_index_get_postings(&engine->index, qt.tokens[i]);
        
        if (!list) {
            char stemmed[MAX_TOKEN_LENGTH];
            stem_russian(qt.tokens[i], stemmed);
            if (strcmp(qt.tokens[i], stemmed) != 0) {
                list = boolean_index_get_postings(&engine->index, stemmed);
            }
        }
        
        if (!list) {
            printf("  '%s' не найдено\n", qt.tokens[i]);
            continue;
        }
        
        printf("  '%s': %d документов\n", qt.tokens[i], list->size);
        
        if (first) {
            intersection = create_posting_list("intersection");
            if (intersection) {
                intersection->doc_ids = (uint32_t*)malloc(sizeof(uint32_t) * list->size);
                if (intersection->doc_ids) {
                    memcpy(intersection->doc_ids, list->doc_ids, sizeof(uint32_t) * list->size);
                    intersection->size = list->size;
                    intersection->capacity = list->size;
                } else {
                    free_posting_list(intersection);
                    intersection = NULL;
                }
            }
            first = 0;
        } else if (intersection) {
            PostingList* new_intersection = postings_intersect(intersection, list);
            free_posting_list(intersection);
            intersection = new_intersection;
        }
        
        if (!intersection || intersection->size == 0) {
            break;
        }
    }
    
    for (int i = 0; i < qt.token_count; i++) {
        if (qt.tokens[i]) {
            free(qt.tokens[i]);
        }
    }
    
    if (!intersection || intersection->size == 0) {
        if (intersection) free_posting_list(intersection);
        printf("  ничего не найдено\n");
        return NULL;
    }
    
    printf("  всего документов: %d\n", intersection->size);
    
    RankedDocument* ranked = (RankedDocument*)malloc(sizeof(RankedDocument) * intersection->size);
    if (!ranked) {
        free_posting_list(intersection);
        return NULL;
    }
    
    for (int i = 0; i < intersection->size; i++) {
        ranked[i].doc_id = intersection->doc_ids[i];
        ranked[i].score = compute_relevance(engine, ranked[i].doc_id, 
                                           (const char**)qt.tokens, qt.token_count);
    }
    
    qsort(ranked, intersection->size, sizeof(RankedDocument), compare_ranked_docs);
    
    int result_size = intersection->size;
    if (result_size > engine->config.max_results) {
        result_size = engine->config.max_results;
    }
    
    SearchResult* results = (SearchResult*)malloc(sizeof(SearchResult) * result_size);
    if (!results) {
        free(ranked);
        free_posting_list(intersection);
        return NULL;
    }
    
    memset(results, 0, sizeof(SearchResult) * result_size);
    
    for (int i = 0; i < result_size; i++) {
        uint32_t doc_id = ranked[i].doc_id;
        results[i].doc_id = doc_id;
        results[i].relevance_score = ranked[i].score;
        
        if (doc_id < engine->doc_count) {
            results[i].meta = engine->documents[doc_id];
        }
        
        if (engine->mongo_loader && doc_id < engine->doc_count) {
            mongo_fetch_snippet(engine->mongo_loader, 
                               engine->documents[doc_id].mongo_id, 
                               results[i].snippet, 
                               sizeof(results[i].snippet));
        } else {
            snprintf(results[i].snippet, sizeof(results[i].snippet), 
                    "Документ %d", doc_id);
        }
    }
    
    printf("  найдено: %d (показано %d)\n", intersection->size, result_size);
    
    *result_count = result_size;
    
    free(ranked);
    free_posting_list(intersection);
    
    return results;
}

char* search_engine_get_snippet(SearchEngine* engine, uint32_t doc_id, char* buffer, int buf_size) {
    if (!engine || !buffer || buf_size <= 0) return NULL;
    
    if (doc_id >= engine->doc_count) {
        snprintf(buffer, buf_size, "[документ %d]", doc_id);
        return buffer;
    }
    
    if (engine->mongo_loader) {
        mongo_fetch_snippet(engine->mongo_loader, 
                           engine->documents[doc_id].mongo_id, 
                           buffer, buf_size);
    } else {
        snprintf(buffer, buf_size, "%s", engine->documents[doc_id].title);
    }
    
    return buffer;
}

void search_engine_free_results(SearchResult* results, int count) {
    (void)count;
    if (results) {
        free(results);
    }
}

int search_engine_doc_count(SearchEngine* engine) {
    return engine ? engine->doc_count : 0;
}

int search_engine_term_count(SearchEngine* engine) {
    return engine ? boolean_index_term_count(&engine->index) : 0;
}

int search_engine_save_index(SearchEngine* engine, const char* filename) {
    if (!engine || !filename) return -1;
    
    printf("Сохранение индекса в %s...\n", filename);
    clock_t start = clock();
    
    if (engine->doc_count == 0) {
        printf("  нет документов для сохранения\n");
        return -1;
    }
    
    FILE* f = fopen(filename, "wb");
    if (!f) {
        printf("  ошибка создания файла %s\n", filename);
        return -1;
    }
    
    size_t written = fwrite(&engine->doc_count, sizeof(int), 1, f);
    if (written != 1) {
        printf("  ошибка записи количества документов\n");
        fclose(f);
        return -1;
    }
    
    printf("  сохраняем %d документов...\n", engine->doc_count);
    
    for (int i = 0; i < engine->doc_count; i++) {
        DocumentMeta* meta = &engine->documents[i];
        
        if (fwrite(meta->mongo_id, 1, sizeof(meta->mongo_id), f) != sizeof(meta->mongo_id)) {
            printf("  ошибка записи mongo_id для документа %d\n", i);
            fclose(f);
            return -1;
        }
        
        if (fwrite(meta->title, 1, sizeof(meta->title), f) != sizeof(meta->title)) {
            printf("  ошибка записи title для документа %d\n", i);
            fclose(f);
            return -1;
        }
        
        if (fwrite(meta->source, 1, sizeof(meta->source), f) != sizeof(meta->source)) {
            printf("  ошибка записи source для документа %d\n", i);
            fclose(f);
            return -1;
        }
        
        if (fwrite(meta->url, 1, sizeof(meta->url), f) != sizeof(meta->url)) {
            printf("  ошибка записи url для документа %d\n", i);
            fclose(f);
            return -1;
        }
        
        if ((i + 1) % 1000 == 0) {
            printf("\r  сохранено %d/%d документов", i + 1, engine->doc_count);
            fflush(stdout);
        }
    }
    printf("\n");
    
    fclose(f);
    
    char index_filename[256];
    snprintf(index_filename, sizeof(index_filename), "%s.index", filename);
    int result = boolean_index_save(&engine->index, index_filename);
    
    double elapsed = (double)(clock() - start) / CLOCKS_PER_SEC;
    printf("  готово за %.1f секунд\n", elapsed);
    
    return result;
}

int search_engine_load_index(SearchEngine* engine, const char* filename, void* mongo_loader) {
    if (!engine || !filename) return -1;
    
    printf("Загрузка индекса из %s...\n", filename);
    clock_t start = clock();
    
    FILE* f = fopen(filename, "rb");
    if (!f) {
        printf("  файл не найден\n");
        return -1;
    }
    
    int doc_count;
    if (fread(&doc_count, sizeof(int), 1, f) != 1) {
        printf("  ошибка чтения количества документов\n");
        fclose(f);
        return -1;
    }
    
    printf("  в файле сохранено документов: %d\n", doc_count);
    
    if (engine->documents) {
        free(engine->documents);
    }
    
    engine->doc_count = doc_count;
    engine->doc_capacity = doc_count + 100;
    engine->documents = (DocumentMeta*)malloc(sizeof(DocumentMeta) * engine->doc_capacity);
    if (!engine->documents) {
        printf("  ошибка выделения памяти\n");
        fclose(f);
        return -1;
    }
    memset(engine->documents, 0, sizeof(DocumentMeta) * engine->doc_capacity);
    
    int read_ok = 1;
    for (int i = 0; i < engine->doc_count; i++) {
        DocumentMeta* meta = &engine->documents[i];
        
        if (fread(meta->mongo_id, 1, sizeof(meta->mongo_id), f) != sizeof(meta->mongo_id)) {
            printf("  ошибка чтения mongo_id для документа %d\n", i);
            read_ok = 0;
            break;
        }
        
        if (fread(meta->title, 1, sizeof(meta->title), f) != sizeof(meta->title)) {
            printf("  ошибка чтения title для документа %d\n", i);
            read_ok = 0;
            break;
        }
        
        if (fread(meta->source, 1, sizeof(meta->source), f) != sizeof(meta->source)) {
            printf("  ошибка чтения source для документа %d\n", i);
            read_ok = 0;
            break;
        }
        
        if (fread(meta->url, 1, sizeof(meta->url), f) != sizeof(meta->url)) {
            printf("  ошибка чтения url для документа %d\n", i);
            read_ok = 0;
            break;
        }
        
        meta->total_terms = 0;
        meta->unique_terms = 0;
    }
    
    fclose(f);
    
    if (!read_ok) {
        free(engine->documents);
        engine->documents = NULL;
        engine->doc_count = 0;
        engine->doc_capacity = 0;
        return -1;
    }
    
    char index_filename[256];
    snprintf(index_filename, sizeof(index_filename), "%s.index", filename);
    
    engine->mongo_loader = mongo_loader;
    int result = boolean_index_load(&engine->index, index_filename);
    
    double elapsed = (double)(clock() - start) / CLOCKS_PER_SEC;
    printf("  загружено за %.1f секунд\n", elapsed);
    printf("  документов: %d, терминов: %d\n", 
           engine->doc_count, boolean_index_term_count(&engine->index));
    
    if (engine->doc_count == 0) {
        printf("  внимание: документов нет, но термины есть. Индекс поврежден.\n");
        return -1;
    }
    
    return result;
}