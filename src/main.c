#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <signal.h>
#include "search_engine.h"
#include "mongo_bridge.h"

#define INDEX_FILE "search_index.dat"

#define ANSI_COLOR_GREEN  "\x1b[32m"
#define ANSI_COLOR_YELLOW "\x1b[33m"
#define ANSI_COLOR_BLUE   "\x1b[34m"
#define ANSI_COLOR_RESET  "\x1b[0m"
#define ANSI_CLEAR_SCREEN "\033[2J\033[1;1H"

SearchEngine* g_engine = NULL;
MongoLoaderHandle g_mongo = NULL;

void sigint_handler(int sig) {
    (void)sig;
    printf("\nЗавершение работы...\n");
    if (g_engine) search_engine_destroy(g_engine);
    if (g_mongo) mongo_disconnect(g_mongo);
    exit(0);
}

void print_banner() {
    printf("\n=== ПОИСКОВАЯ СИСТЕМА ===\n");
    printf("Корпус: %d документов\n\n", 
           g_engine ? search_engine_doc_count(g_engine) : 0);
}

void print_help() {
    printf("Команды:\n");
    printf("  /help     - справка\n");
    printf("  /stats    - статистика\n");
    printf("  /clear    - очистить экран\n");
    printf("  /doc N    - показать документ N\n");
    printf("  /quit     - выход\n");
    printf("\nВведите слова для поиска (AND).\n");
}

void print_stats(SearchEngine* engine) {
    printf("\nСтатистика:\n");
    printf("  Документов: %d\n", search_engine_doc_count(engine));
    printf("  Терминов: %d\n", search_engine_term_count(engine));
    printf("  Размер индекса: %.1f MB\n", 
           (float)(search_engine_term_count(engine) * 50) / (1024 * 1024));
    printf("\n");
}

void print_results(SearchResult* results, int count) {
    if (!results || count == 0) {
        printf("  Ничего не найдено.\n");
        return;
    }
    
    printf("\nНайдено документов: %d\n", count);
    printf("----------------------------------------\n");
    
    int show = count < 10 ? count : 10;
    for (int i = 0; i < show; i++) {
        printf("[%d] ", i + 1);
        if (results[i].meta.title[0]) {
            printf("%s\n", results[i].meta.title);
        } else {
            printf("Документ #%d\n", results[i].doc_id);
        }
        
        printf("    источник: %s\n", results[i].meta.source);
        
        char short_url[80];
        strncpy(short_url, results[i].meta.url, 79);
        short_url[79] = '\0';
        printf("    url: %s\n", short_url);
        
        printf("    текст: %.100s\n", results[i].snippet);
        
        if (i < show - 1) {
            printf("    ---\n");
        }
    }
    
    if (count > show) {
        printf("    ... и еще %d документов. /doc N для просмотра.\n", count - show);
    }
    printf("\n");
}

void show_document_details(SearchEngine* engine, int doc_num, 
                          SearchResult* last_results, int last_count,
                          MongoLoaderHandle mongo) {
    if (doc_num < 1 || doc_num > last_count) {
        printf("Неверный номер документа. Доступны: 1-%d\n", last_count);
        return;
    }
    
    SearchResult* res = &last_results[doc_num - 1];
    
    printf("\nДокумент #%d\n", doc_num);
    printf("  id: %s\n", res->meta.mongo_id);
    printf("  источник: %s\n", res->meta.source);
    printf("  url: %s\n", res->meta.url);
    printf("  заголовок: %s\n", res->meta.title[0] ? res->meta.title : "[нет]");
    
    printf("\n  Текст документа (первые 500 символов):\n");
    if (mongo) {
        char full_text[4096];
        mongo_fetch_snippet(mongo, res->meta.mongo_id, full_text, sizeof(full_text));
        printf("    ");
        char* p = full_text;
        int line_len = 0;
        while (*p && (p - full_text) < 500) {
            if (line_len == 0) printf("    ");
            printf("%c", *p);
            line_len++;
            if (*p == '\n' || line_len > 70) {
                printf("\n");
                line_len = 0;
            }
            p++;
        }
        if (*p) printf("...\n");
    }
    printf("\n");
}

int main(int argc, char** argv) {
    signal(SIGINT, sigint_handler);
    
    const char* db_uri = "mongodb://localhost:27017";
    const char* db_name = "lab_corpus";
    const char* collection = "documents_clean";
    int limit = 0;
    
    if (argc > 1) db_uri = argv[1];
    if (argc > 2) db_name = argv[2];
    if (argc > 3) collection = argv[3];
    if (argc > 4) limit = atoi(argv[4]);
    
    printf("Подключение к MongoDB...\n");
    g_mongo = mongo_connect(db_uri, db_name, collection);
    if (!g_mongo || !mongo_is_connected(g_mongo)) {
        printf("Ошибка подключения к MongoDB.\n");
        return 1;
    }
    
    int total_docs = mongo_get_document_count(g_mongo);
    printf("Документов в базе: %d\n", total_docs);
    
    SearchEngineConfig config;
    search_engine_config_init(&config);
    
    SearchEngine engine;
    search_engine_init(&engine, &config, g_mongo);
    g_engine = &engine;
    
    if (access(INDEX_FILE, F_OK) != -1) {
        printf("Загрузка индекса...\n");
        if (search_engine_load_index(&engine, INDEX_FILE, g_mongo) == 0) {
            printf("Индекс загружен.\n");
        } else {
            printf("Ошибка загрузки. Построение заново...\n");
            search_engine_build_index(&engine, db_uri, db_name, collection, limit);
            search_engine_save_index(&engine, INDEX_FILE);
        }
    } else {
        printf("Индекс не найден. Построение...\n");
        search_engine_build_index(&engine, db_uri, db_name, collection, limit);
        search_engine_save_index(&engine, INDEX_FILE);
    }
    
    if (search_engine_doc_count(&engine) == 0) {
        printf("Ошибка: индекс пуст.\n");
        mongo_disconnect(g_mongo);
        return 1;
    }
    
    print_stats(&engine);
    print_help();
    
    SearchResult* last_results = NULL;
    int last_count = 0;
    char input[512];
    
    while (1) {
        printf("> ");
        fflush(stdout);
        
        if (!fgets(input, sizeof(input), stdin)) break;
        
        size_t len = strlen(input);
        if (len > 0 && input[len-1] == '\n') input[len-1] = '\0';
        if (strlen(input) == 0) continue;
        
        if (input[0] == '/') {
            if (strcmp(input, "/quit") == 0) {
                printf("До свидания.\n");
                break;
            }
            else if (strcmp(input, "/help") == 0) {
                print_help();
                continue;
            }
            else if (strcmp(input, "/stats") == 0) {
                print_stats(&engine);
                continue;
            }
            else if (strcmp(input, "/clear") == 0) {
                printf(ANSI_CLEAR_SCREEN);
                print_banner();
                continue;
            }
            else if (strncmp(input, "/doc", 4) == 0 && last_results) {
                int n = atoi(input + 5);
                show_document_details(&engine, n, last_results, last_count, g_mongo);
                continue;
            }
            else {
                printf("Неизвестная команда. /help для справки.\n");
                continue;
            }
        }
        
        clock_t start = clock();
        
        if (last_results) search_engine_free_results(last_results, last_count);
        last_results = search_engine_find(&engine, input, &last_count);
        
        clock_t end = clock();
        double elapsed = (double)(end - start) / CLOCKS_PER_SEC * 1000;
        
        print_results(last_results, last_count);
        printf("  (%d ms)\n", (int)elapsed);
    }
    
    if (last_results) search_engine_free_results(last_results, last_count);
    search_engine_destroy(&engine);
    mongo_disconnect(g_mongo);
    
    return 0;
}