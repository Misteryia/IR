#!/usr/bin/env python3

import yaml
import re
import sys
from bs4 import BeautifulSoup, Comment
from pymongo import MongoClient, ASCENDING
from typing import Dict, Any, Optional

UNWANTED_TAGS = [
    "script", "style", "noscript", 
    "header", "footer", "nav", 
    "aside", "form", "iframe"
]

class TextCleaner:
    
    def __init__(self, config_path: str):
        self.config = self._load_config(config_path)
        self.client = None
        self.db = None
        self.source_collection = None
        self.target_collection = None
        
    def _load_config(self, path: str) -> Dict[str, Any]:
        try:
            with open(path, 'r', encoding='utf-8') as file:
                return yaml.safe_load(file)
        except FileNotFoundError:
            print(f"Ошибка: файл {path} не найден")
            sys.exit(1)
        except yaml.YAMLError as e:
            print(f"Ошибка при парсинге YAML: {e}")
            sys.exit(1)
    
    def connect_to_database(self):
        try:
            db_config = self.config.get('db', {})
            connection_string = db_config.get('uri', 'mongodb://localhost:27017')
            database_name = db_config.get('name', 'lab_corpus')
            
            self.client = MongoClient(connection_string)
            self.db = self.client[database_name]
            
            self.client.admin.command('ping')
            print(f"Подключено к MongoDB: {connection_string}")
            
        except Exception as e:
            print(f"Ошибка подключения к MongoDB: {e}")
            sys.exit(1)
    
    def setup_collections(self):
        self.source_collection = self.db['documents']
        self.target_collection = self.db['documents_clean']
        print(f"Источник: {self.source_collection.name}")
        print(f"Приемник: {self.target_collection.name}")
    
    def create_indexes(self):
        print("Создание индексов...")
        
        self.target_collection.create_index(
            [('url_norm', ASCENDING)], 
            unique=True,
            name='unique_url_norm'
        )
        
        self.target_collection.create_index(
            [('source', ASCENDING)],
            name='source_index'
        )
        
        print("Индексы созданы")
    
    @staticmethod
    def extract_text_from_html(html_content: str) -> str:
        if not html_content or not isinstance(html_content, str):
            return ""
        
        soup = BeautifulSoup(html_content, 'lxml')
        
        for tag_name in UNWANTED_TAGS:
            for element in soup.find_all(tag_name):
                element.decompose()
        
        for comment in soup.find_all(string=lambda text: isinstance(text, Comment)):
            comment.extract()
        
        raw_text = soup.get_text(separator=' ')
        
        cleaned = re.sub(r'\s+', ' ', raw_text)
        
        return cleaned.strip()
    
    def process_documents(self, batch_size: int = 500) -> int:
        query = {'raw_html': {'$exists': True}}
        projection = {
            'url_norm': 1, 
            'url': 1, 
            'source': 1, 
            'raw_html': 1, 
            'fetched_at': 1
        }
        
        documents = self.source_collection.find(query, projection)
        total_processed = 0
        error_count = 0
        
        print("Начало обработки документов...")
        
        for doc in documents:
            try:
                normalized_url = doc.get('url_norm')
                if not normalized_url:
                    continue
                
                html = doc.get('raw_html', '')
                clean_text = self.extract_text_from_html(html)
                
                clean_document = {
                    'url_norm': normalized_url,
                    'url': doc.get('url'),
                    'source': doc.get('source'),
                    'fetched_at': doc.get('fetched_at'),
                    'clean_text': clean_text,
                    'processed_at': int(time.time())
                }
                
                self.target_collection.update_one(
                    {'url_norm': normalized_url},
                    {'$set': clean_document},
                    upsert=True
                )
                
                total_processed += 1
                
                if total_processed % batch_size == 0:
                    print(f"Обработано документов: {total_processed}")
                
            except Exception as e:
                error_count += 1
                print(f"Ошибка при обработке {doc.get('url', 'неизвестный URL')}: {e}")
        
        print(f"Обработка завершена. Успешно: {total_processed}, Ошибок: {error_count}")
        return total_processed
    
    def get_statistics(self) -> Dict[str, int]:
        stats = {
            'source_total': self.source_collection.count_documents({}),
            'source_with_html': self.source_collection.count_documents({'raw_html': {'$exists': True}}),
            'target_total': self.target_collection.count_documents({}),
            'target_with_text': self.target_collection.count_documents({'clean_text': {'$exists': True}})
        }
        
        pipeline = [
            {'$group': {'_id': '$source', 'count': {'$sum': 1}}}
        ]
        
        source_stats = list(self.target_collection.aggregate(pipeline))
        stats['by_source'] = {item['_id']: item['count'] for item in source_stats}
        
        return stats
    
    def print_statistics(self):
        stats = self.get_statistics()
        
        print("\n" + "=" * 50)
        print("СТАТИСТИКА")
        print("=" * 50)
        print(f"Исходная коллекция (documents):")
        print(f"  Всего документов: {stats['source_total']}")
        print(f"  С HTML: {stats['source_with_html']}")
        print(f"\nЦелевая коллекция (documents_clean):")
        print(f"  Всего документов: {stats['target_total']}")
        print(f"  С чистым текстом: {stats['target_with_text']}")
        
        if stats['by_source']:
            print(f"\nПо источникам:")
            for source, count in stats['by_source'].items():
                print(f"  {source}: {count}")
        print("=" * 50)
    
    def run(self):
        print("\n" + "=" * 50)
        print("ОЧИСТКА HTML ДОКУМЕНТОВ")
        print("=" * 50)
        
        self.connect_to_database()
        
        self.setup_collections()
        
        self.create_indexes()
        
        start_time = time.time()
        processed = self.process_documents()
        elapsed = time.time() - start_time
        
        print(f"\nВремя выполнения: {elapsed:.2f} секунд")
        print(f"Скорость: {processed/elapsed:.1f} документов/сек")
        
        self.print_statistics()
        
        if self.client:
            self.client.close()
            print("Соединение с MongoDB закрыто")

def main():
    if len(sys.argv) != 2:
        print("Использование: python document_cleaner.py config.yaml")
        sys.exit(1)
    
    global time
    import time
    
    cleaner = TextCleaner(sys.argv[1])
    
    try:
        cleaner.run()
    except KeyboardInterrupt:
        print("\n\nОчистка прервана пользователем")
        if cleaner.client:
            cleaner.client.close()
        sys.exit(0)
    except Exception as e:
        print(f"\nКритическая ошибка: {e}")
        if cleaner.client:
            cleaner.client.close()
        sys.exit(1)

if __name__ == "__main__":
    main()