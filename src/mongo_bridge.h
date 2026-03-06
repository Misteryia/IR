#ifndef MONGO_BRIDGE_H
#define MONGO_BRIDGE_H

#ifdef __cplusplus
extern "C" {
#endif

typedef void* MongoLoaderHandle;

typedef struct {
    char id[32];
    char title[512];
    char source[64];
    char url[1024];
    char text[65536];
} MongoDocument;

MongoLoaderHandle mongo_connect(const char* uri, const char* db_name, const char* collection);
void mongo_disconnect(MongoLoaderHandle handle);
int mongo_get_document_count(MongoLoaderHandle handle);
int mongo_fetch_document(MongoLoaderHandle handle, const char* id, MongoDocument* doc);
int mongo_fetch_all_documents(MongoLoaderHandle handle, MongoDocument* docs, int max_docs);
void mongo_fetch_snippet(MongoLoaderHandle handle, const char* id, char* buffer, int buf_size);
int mongo_is_connected(MongoLoaderHandle handle);

#ifdef __cplusplus
}
#endif
#endif