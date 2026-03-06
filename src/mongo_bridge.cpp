#include "mongo_bridge.h"
#include <mongocxx/client.hpp>
#include <mongocxx/instance.hpp>
#include <mongocxx/uri.hpp>
#include <mongocxx/options/find.hpp>
#include <bsoncxx/json.hpp>
#include <bsoncxx/builder/basic/document.hpp>
#include <bsoncxx/builder/basic/kvp.hpp>
#include <bsoncxx/oid.hpp>
#include <cstring>
#include <iostream>
#include <mutex>
#include <cstdio>

using bsoncxx::builder::basic::kvp;
using bsoncxx::builder::basic::make_document;

static mongocxx::instance& get_mongo_instance() {
    static mongocxx::instance instance{};
    return instance;
}

class MongoLoaderImpl {
public:
    mongocxx::client client;
    mongocxx::collection collection;
    
    MongoLoaderImpl(const char* uri, const char* db, const char* coll) 
        : client(mongocxx::uri{uri})
    {
        get_mongo_instance();
        
        try {
            auto database = client[db];
            collection = database[coll];
            
            client["admin"].run_command(make_document(kvp("ping", 1)));
        } catch (const std::exception& e) {
            fprintf(stderr, "ошибка подключения к MongoDB: %s\n", e.what());
            throw;
        }
    }
    
    ~MongoLoaderImpl() {
    }
    
    bool is_connected() {
        try {
            client["admin"].run_command(make_document(kvp("ping", 1)));
            return true;
        } catch (const std::exception& e) {
            fprintf(stderr, "ошибка ping MongoDB: %s\n", e.what());
            return false;
        }
    }
    
    int count_documents() {
        try {
            return static_cast<int>(collection.count_documents({}));
        } catch (const std::exception& e) {
            fprintf(stderr, "ошибка подсчета документов: %s\n", e.what());
            return 0;
        }
    }
    
    bool fetch_document(const char* id, MongoDocument* doc) {
        try {
            bsoncxx::oid oid{id};
            auto filter = make_document(kvp("_id", oid));
            
            auto result = collection.find_one(filter.view());
            if (!result) return false;
            
            auto& view = *result;
            
            strncpy(doc->id, id, sizeof(doc->id) - 1);
            doc->id[sizeof(doc->id) - 1] = '\0';
            
            auto title_elem = view["title"];
            if (title_elem && title_elem.type() == bsoncxx::type::k_string) {
                auto sv = title_elem.get_string().value;
                strncpy(doc->title, sv.data(), sizeof(doc->title) - 1);
                doc->title[sizeof(doc->title) - 1] = '\0';
            } else {
                doc->title[0] = '\0';
            }
            
            auto source_elem = view["source"];
            if (source_elem && source_elem.type() == bsoncxx::type::k_string) {
                auto sv = source_elem.get_string().value;
                strncpy(doc->source, sv.data(), sizeof(doc->source) - 1);
                doc->source[sizeof(doc->source) - 1] = '\0';
            } else {
                doc->source[0] = '\0';
            }
            
            auto url_elem = view["url"];
            if (url_elem && url_elem.type() == bsoncxx::type::k_string) {
                auto sv = url_elem.get_string().value;
                strncpy(doc->url, sv.data(), sizeof(doc->url) - 1);
                doc->url[sizeof(doc->url) - 1] = '\0';
            } else {
                doc->url[0] = '\0';
            }
            
            auto text_elem = view["clean_text"];
            if (text_elem && text_elem.type() == bsoncxx::type::k_string) {
                auto sv = text_elem.get_string().value;
                strncpy(doc->text, sv.data(), sizeof(doc->text) - 1);
                doc->text[sizeof(doc->text) - 1] = '\0';
            } else {
                doc->text[0] = '\0';
            }
            
            return true;
        } catch (const std::exception& e) {
            fprintf(stderr, "ошибка загрузки документа: %s\n", e.what());
            return false;
        }
    }
    
    int fetch_all_documents(MongoDocument* docs, int max_docs) {
        try {
            int count = 0;
            auto cursor = collection.find({});
            
            for (auto&& doc : cursor) {
                if (count >= max_docs) break;
                
                auto id_elem = doc["_id"];
                if (id_elem && id_elem.type() == bsoncxx::type::k_oid) {
                    std::string id_str = id_elem.get_oid().value.to_string();
                    
                    MongoDocument temp_doc;
                    if (fetch_document(id_str.c_str(), &temp_doc)) {
                        docs[count] = temp_doc;
                        count++;
                    }
                }
            }
            
            return count;
        } catch (const std::exception& e) {
            fprintf(stderr, "ошибка загрузки всех документов: %s\n", e.what());
            return 0;
        }
    }
    
    void fetch_snippet(const char* id, char* buffer, int buf_size) {
        if (!buffer || buf_size <= 0) return;
        
        try {
            bsoncxx::oid oid{id};
            auto filter = make_document(kvp("_id", oid));
            
            mongocxx::options::find opts;
            opts.projection(make_document(kvp("clean_text", 1)));
            
            auto result = collection.find_one(filter.view(), opts);
            if (!result) {
                snprintf(buffer, buf_size, "[документ не найден]");
                return;
            }
            
            auto text_elem = (*result)["clean_text"];
            if (!text_elem || text_elem.type() != bsoncxx::type::k_string) {
                snprintf(buffer, buf_size, "[текст отсутствует]");
                return;
            }
            
            auto sv = text_elem.get_string().value;
            std::string text(sv.data(), sv.size());
            
            if (text.length() > (size_t)buf_size - 4) {
                text = text.substr(0, buf_size - 4);
                
                size_t last_space = text.find_last_of(' ');
                if (last_space != std::string::npos && last_space > (size_t)buf_size / 2) {
                    text = text.substr(0, last_space);
                }
                text += "...";
            }
            
            strncpy(buffer, text.c_str(), buf_size - 1);
            buffer[buf_size - 1] = '\0';
            
        } catch (const std::exception& e) {
            snprintf(buffer, buf_size, "[ошибка: %s]", e.what());
        }
    }
};

extern "C" {

MongoLoaderHandle mongo_connect(const char* uri, const char* db_name, const char* collection) {
    try {
        get_mongo_instance();
        
        auto* impl = new MongoLoaderImpl(uri, db_name, collection);
        return static_cast<void*>(impl);
    } catch (const std::exception& e) {
        fprintf(stderr, "не удалось подключиться к MongoDB: %s\n", e.what());
        return nullptr;
    }
}

void mongo_disconnect(MongoLoaderHandle handle) {
    if (handle) {
        delete static_cast<MongoLoaderImpl*>(handle);
    }
}

int mongo_get_document_count(MongoLoaderHandle handle) {
    if (!handle) return 0;
    return static_cast<MongoLoaderImpl*>(handle)->count_documents();
}

int mongo_fetch_document(MongoLoaderHandle handle, const char* id, MongoDocument* doc) {
    if (!handle || !id || !doc) return 0;
    return static_cast<MongoLoaderImpl*>(handle)->fetch_document(id, doc) ? 1 : 0;
}

int mongo_fetch_all_documents(MongoLoaderHandle handle, MongoDocument* docs, int max_docs) {
    if (!handle || !docs || max_docs <= 0) return 0;
    return static_cast<MongoLoaderImpl*>(handle)->fetch_all_documents(docs, max_docs);
}

void mongo_fetch_snippet(MongoLoaderHandle handle, const char* id, char* buffer, int buf_size) {
    if (!handle || !id || !buffer || buf_size <= 0) return;
    static_cast<MongoLoaderImpl*>(handle)->fetch_snippet(id, buffer, buf_size);
}

int mongo_is_connected(MongoLoaderHandle handle) {
    if (!handle) return 0;
    return static_cast<MongoLoaderImpl*>(handle)->is_connected() ? 1 : 0;
}

}