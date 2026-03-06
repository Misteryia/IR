import time
import yaml
import hashlib
import requests
import re
from urllib.parse import urlsplit, urlunsplit, urldefrag, urljoin
from pymongo import MongoClient, ASCENDING
from pymongo.errors import DuplicateKeyError
from datetime import datetime
import sys
from typing import Optional, Dict, List, Set

class Crawler:
    def __init__(self, cfg_path: str):
        with open(cfg_path, "r", encoding="utf-8") as f:
            self.cfg = yaml.safe_load(f)
        
        self.client = MongoClient(self.cfg["db"]["uri"])
        self.db = self.client[self.cfg["db"]["name"]]
        
        self._ensure_indexes()
        
        self.ua = self.cfg["logic"]["user_agent"]
        self.timeout = self.cfg["logic"]["timeout_seconds"]
        self.max_retries = self.cfg["logic"]["max_retries"]
        self.delay = self.cfg["logic"]["delay_seconds"]
        
        self.wikisource_target = self.cfg["logic"]["wikisource_target"]
        self.libru_target = self.cfg["logic"]["libru_target"]
        
        self.session = requests.Session()
        self.session.headers.update({"User-Agent": self.ua})
        
        self.stats = {
            "wikisource_ru_new": 0,
            "wikisource_ru_304": 0,
            "wikisource_ru_cached": 0,
            "wikisource_ru_error": 0,
            "libru_new": 0,
            "libru_304": 0,
            "libru_cached": 0,
            "libru_error": 0,
            "libru_links_added": 0
        }
        
    def _ensure_indexes(self):
        try:
            self.db.documents.create_index([("url_norm", ASCENDING)], unique=True)
            self.db.documents.create_index([("source", ASCENDING)])
            
            self.db.queue.create_index([("url_norm", ASCENDING)], unique=True)
            self.db.queue.create_index([("status", ASCENDING)])
            self.db.queue.create_index([("source", ASCENDING), ("status", ASCENDING)])
        except Exception as e:
            print(f"Предупреждение при создании индексов: {e}")
    
    def normalize_url(self, url: str) -> str:
        try:
            url, _ = urldefrag(url)
            parts = urlsplit(url)
            scheme = (parts.scheme or "https").lower()
            netloc = (parts.netloc or "").lower()
            path = parts.path or "/"
            query = parts.query
            return urlunsplit((scheme, netloc, path, query, ""))
        except Exception as e:
            print(f"Ошибка нормализации URL {url}: {e}")
            return url
    
    def sha256_text(self, text: str) -> str:
        return hashlib.sha256(text.encode("utf-8", errors="ignore")).hexdigest()
    
    def now_ts(self) -> int:
        return int(time.time())
    
    def queue_put(self, source: str, url: str) -> bool:
        try:
            url_norm = self.normalize_url(url)
            
            priority = 1 if source == "wikisource_ru" else 2
            
            doc = {
                "url_norm": url_norm,
                "url": url,
                "source": source,
                "priority": priority,
                "status": "pending",
                "attempts": 0,
                "created_at": self.now_ts(),
                "updated_at": self.now_ts(),
                "next_fetch_at": float(self.now_ts())
            }
            
            self.db.queue.insert_one(doc)
            return True
        except DuplicateKeyError:
            return False
        except Exception as e:
            print(f"Ошибка при добавлении в очередь {url}: {e}")
            return False
    
    def seed_wikisource(self):
        print("\n=== Загрузка URL из Викитеки ===")
        
        wikisource_cfg = None
        for s in self.cfg["sources"]:
            if s["name"] == "wikisource_ru":
                wikisource_cfg = s
                break
        
        if not wikisource_cfg:
            print("Ошибка: не найдена конфигурация для wikisource")
            return 0
        
        api_url = wikisource_cfg["seed"]["api_url"]
        base_url = wikisource_cfg["url_builder"]["base"]
        
        params = {
            "action": "query",
            "format": "json",
            "list": "allpages",
            "apnamespace": 0,
            "aplimit": 50
        }
        
        inserted = 0
        continue_param = {}
        max_to_add = self.wikisource_target * 2
        
        while inserted < max_to_add:
            current_params = params.copy()
            current_params.update(continue_param)
            
            try:
                print(f"  Запрос к API... (добавлено: {inserted})")
                response = self.session.get(api_url, params=current_params, timeout=30)
                response.raise_for_status()
                data = response.json()
                
                pages = data.get("query", {}).get("allpages", [])
                for page in pages:
                    title = page["title"]
                    url = base_url + title.replace(" ", "_")
                    
                    if self.queue_put("wikisource_ru", url):
                        inserted += 1
                    
                    if inserted >= max_to_add:
                        break
                
                if "continue" in data and inserted < max_to_add:
                    continue_param = data["continue"]
                else:
                    break
                    
            except Exception as e:
                print(f"  Ошибка при загрузке из API: {e}")
                break
        
        print(f"  Добавлено URL в очередь: {inserted}")
        return inserted
    
    def seed_libru(self):
        print("\n=== Загрузка URL из lib.ru ===")
        
        libru_cfg = None
        for s in self.cfg["sources"]:
            if s["name"] == "libru":
                libru_cfg = s
                break
        
        if not libru_cfg:
            print("Ошибка: не найдена конфигурация для lib.ru")
            return 0
        
        inserted = 0
        urls = libru_cfg["seed"].get("urls", [])
        
        print(f"  Добавляем {len(urls)} начальных URL...")
        for url in urls:
            if self.queue_put("libru", url):
                inserted += 1
        
        print(f"  Добавлено URL в очередь: {inserted}")
        return inserted
    
    def extract_links_from_html(self, html: str, base_url: str) -> Set[str]:
        links = set()
        
        for match in re.finditer(r'href="([^"]*)"', html, re.IGNORECASE):
            try:
                href = match.group(1)
                
                if not href or href.startswith(('#', 'javascript:', 'mailto:')):
                    continue
                
                full_url = urljoin(base_url, href)
                
                if 'lib.ru' in full_url:
                    norm_url = self.normalize_url(full_url)
                    links.add(norm_url)
            except Exception as e:
                continue
        
        return links
    
    def get_next_job(self) -> Optional[Dict]:
        try:
            current_time = float(self.now_ts())
            
            wikisource_count = self.db.documents.count_documents({"source": "wikisource_ru"})
            libru_count = self.db.documents.count_documents({"source": "libru"})
            
            if wikisource_count < self.wikisource_target:
                job = self.db.queue.find_one_and_update(
                    {
                        "status": "pending",
                        "next_fetch_at": {"$lte": current_time},
                        "source": "wikisource_ru"
                    },
                    {
                        "$set": {
                            "status": "in_progress",
                            "updated_at": self.now_ts()
                        }
                    },
                    sort=[("priority", 1), ("next_fetch_at", 1)]
                )
                if job:
                    return job
            
            if libru_count < self.libru_target:
                job = self.db.queue.find_one_and_update(
                    {
                        "status": "pending",
                        "next_fetch_at": {"$lte": current_time},
                        "source": "libru"
                    },
                    {
                        "$set": {
                            "status": "in_progress",
                            "updated_at": self.now_ts()
                        }
                    },
                    sort=[("priority", 1), ("next_fetch_at", 1)]
                )
                if job:
                    return job
            
            return self.db.queue.find_one_and_update(
                {"status": "pending", "next_fetch_at": {"$lte": current_time}},
                {"$set": {"status": "in_progress", "updated_at": self.now_ts()}},
                sort=[("priority", 1), ("next_fetch_at", 1)]
            )
        except Exception as e:
            print(f"Ошибка при получении задачи: {e}")
            return None
    
    def mark_job_done(self, url_norm: str, success: bool = True):
        try:
            if success:
                self.db.queue.update_one(
                    {"url_norm": url_norm},
                    {
                        "$set": {
                            "status": "done",
                            "updated_at": self.now_ts(),
                            "next_fetch_at": float(self.now_ts() + 30 * 24 * 60 * 60)
                        }
                    }
                )
            else:
                job = self.db.queue.find_one({"url_norm": url_norm})
                if job:
                    attempts = job.get("attempts", 0) + 1
                    if attempts >= self.max_retries:
                        self.db.queue.update_one(
                            {"url_norm": url_norm},
                            {
                                "$set": {
                                    "status": "error",
                                    "attempts": attempts,
                                    "updated_at": self.now_ts()
                                }
                            }
                        )
                    else:
                        self.db.queue.update_one(
                            {"url_norm": url_norm},
                            {
                                "$set": {
                                    "status": "pending",
                                    "attempts": attempts,
                                    "updated_at": self.now_ts(),
                                    "next_fetch_at": float(self.now_ts() + 60)
                                }
                            }
                        )
        except Exception as e:
            print(f"Ошибка при обновлении задачи {url_norm}: {e}")
    
    def fetch_page(self, url: str, url_norm: str, source: str):
        
        try:
            source_count = self.db.documents.count_documents({"source": source})
            target = self.wikisource_target if source == "wikisource_ru" else self.libru_target
            
            if source_count >= target:
                print(f"  Лимит для {source} достигнут ({source_count}/{target})")
                self.mark_job_done(url_norm, success=True)
                return
            
            prev_doc = self.db.documents.find_one({"url_norm": url_norm})
            
            headers = {"User-Agent": self.ua}
            if prev_doc:
                if prev_doc.get("etag"):
                    headers["If-None-Match"] = prev_doc["etag"]
                if prev_doc.get("last_modified"):
                    headers["If-Modified-Since"] = prev_doc["last_modified"]
            
            print(f"  Загрузка: {url}")
            response = self.session.get(url, headers=headers, timeout=self.timeout)
            
            if response.status_code == 304:
                print(f"    304 Not Modified")
                self.db.documents.update_one(
                    {"url_norm": url_norm},
                    {"$set": {"fetched_at": self.now_ts()}},
                    upsert=True
                )
                self.mark_job_done(url_norm, success=True)
                stats_key = f"{source}_304"
                if stats_key in self.stats:
                    self.stats[stats_key] += 1
                
            elif response.status_code == 200:
                html = response.text
                content_hash = self.sha256_text(html)
                
                changed = not prev_doc or prev_doc.get("content_hash") != content_hash
                
                doc_data = {
                    "url": url,
                    "url_norm": url_norm,
                    "source": source,
                    "fetched_at": self.now_ts(),
                    "raw_html": html,
                    "etag": response.headers.get("ETag"),
                    "last_modified": response.headers.get("Last-Modified"),
                    "content_hash": content_hash,
                }
                
                if changed:
                    self.db.documents.update_one(
                        {"url_norm": url_norm},
                        {"$set": doc_data},
                        upsert=True
                    )
                    print(f"    Документ сохранен")
                    stats_key = f"{source}_new"
                    if stats_key in self.stats:
                        self.stats[stats_key] += 1
                    
                    if source == "libru":
                        new_links = self.extract_links_from_html(html, url)
                        added = 0
                        for link in new_links:
                            if self.queue_put(source, link):
                                added += 1
                        if added > 0:
                            print(f"    Добавлено новых ссылок: {added}")
                            self.stats["libru_links_added"] += added
                else:
                    self.db.documents.update_one(
                        {"url_norm": url_norm},
                        {"$set": {
                            "fetched_at": self.now_ts(),
                            "etag": response.headers.get("ETag"),
                            "last_modified": response.headers.get("Last-Modified"),
                        }}
                    )
                    print(f"    Контент не изменился")
                    stats_key = f"{source}_cached"
                    if stats_key in self.stats:
                        self.stats[stats_key] += 1
                
                self.mark_job_done(url_norm, success=True)
            else:
                print(f"    Ошибка HTTP {response.status_code}")
                self.mark_job_done(url_norm, success=False)
                stats_key = f"{source}_error"
                if stats_key in self.stats:
                    self.stats[stats_key] += 1
                    
        except requests.exceptions.Timeout:
            print(f"    Таймаут")
            self.mark_job_done(url_norm, success=False)
            stats_key = f"{source}_error"
            if stats_key in self.stats:
                self.stats[stats_key] += 1
        except requests.exceptions.RequestException as e:
            print(f"    Ошибка запроса: {e}")
            self.mark_job_done(url_norm, success=False)
            stats_key = f"{source}_error"
            if stats_key in self.stats:
                self.stats[stats_key] += 1
        except Exception as e:
            print(f"    Неожиданная ошибка: {e}")
            self.mark_job_done(url_norm, success=False)
    
    def print_stats(self):
        print("\n" + "=" * 60)
        print("СТАТИСТИКА")
        print("=" * 60)
        
        try:
            total_docs = self.db.documents.count_documents({})
            wikisource_docs = self.db.documents.count_documents({"source": "wikisource_ru"})
            libru_docs = self.db.documents.count_documents({"source": "libru"})
            
            print(f"\nДокументы в базе:")
            print(f"  Всего: {total_docs}")
            print(f"  Викитека: {wikisource_docs}/{self.wikisource_target} ({wikisource_docs/self.wikisource_target*100:.1f}%)")
            print(f"  Lib.ru: {libru_docs}/{self.libru_target} ({libru_docs/self.libru_target*100:.1f}%)")
            
            queue_total = self.db.queue.count_documents({})
            queue_pending = self.db.queue.count_documents({"status": "pending"})
            queue_done = self.db.queue.count_documents({"status": "done"})
            queue_error = self.db.queue.count_documents({"status": "error"})
            
            print(f"\nОчередь:")
            print(f"  Всего задач: {queue_total}")
            print(f"  Ожидают: {queue_pending}")
            print(f"  Выполнено: {queue_done}")
            print(f"  Ошибок: {queue_error}")
            
            wiki_pending = self.db.queue.count_documents({"source": "wikisource_ru", "status": "pending"})
            libru_pending = self.db.queue.count_documents({"source": "libru", "status": "pending"})
            
            print(f"\nВ очереди по источникам:")
            print(f"  Викитека ожидает: {wiki_pending}")
            print(f"  Lib.ru ожидает: {libru_pending}")
            
        except Exception as e:
            print(f"Ошибка при получении статистики из БД: {e}")
        
        print(f"\nСтатистика работы:")
        for key, value in self.stats.items():
            if value > 0:
                print(f"  {key}: {value}")
    
    def run(self):
        print("\n" + "=" * 60)
        print("ПРОСТОЙ КРАУЛЕР ДЛЯ СБОРА КОРПУСА")
        print("=" * 60)
        print(f"\nКонфигурация:")
        print(f"  Цель Викитека: {self.wikisource_target} документов")
        print(f"  Цель Lib.ru: {self.libru_target} документов")
        print(f"  Задержка: {self.delay} сек")
        print(f"  Max попыток: {self.max_retries}")
        
        try:
            queue_size = self.db.queue.count_documents({})
            
            if queue_size == 0:
                print("\nОчередь пуста. Выполняем начальное заполнение...")
                self.seed_wikisource()
                self.seed_libru()
            else:
                print(f"\nОчередь не пуста ({queue_size} задач). Продолжаем работу.")
            
            print("\n" + "=" * 60)
            print("НАЧАЛО СБОРА")
            print("=" * 60)
            
            last_stats_time = time.time()
            request_count = 0
            
            while True:
                wikisource_docs = self.db.documents.count_documents({"source": "wikisource_ru"})
                libru_docs = self.db.documents.count_documents({"source": "libru"})
                
                if wikisource_docs >= self.wikisource_target and libru_docs >= self.libru_target:
                    print("\n" + "=" * 60)
                    print("ЦЕЛЬ ДОСТИГНУТА!")
                    print("=" * 60)
                    break
                
                job = self.get_next_job()
                
                if not job:
                    print("\nНет задач в очереди. Ожидание...")
                    time.sleep(10)
                    continue
                
                request_count += 1
                
                current_time = time.time()
                if request_count % 10 == 0 or current_time - last_stats_time > 15:
                    print(f"\n[{datetime.now().strftime('%H:%M:%S')}] "
                          f"Запросов: {request_count} | "
                          f"Викитека: {wikisource_docs}/{self.wikisource_target} | "
                          f"Lib.ru: {libru_docs}/{self.libru_target}")
                    last_stats_time = current_time
                
                self.fetch_page(
                    url=job["url"],
                    url_norm=job["url_norm"],
                    source=job["source"]
                )
                
                time.sleep(self.delay)
                
        except KeyboardInterrupt:
            print("\n\nКраулер остановлен пользователем")
        except Exception as e:
            print(f"\nКритическая ошибка: {e}")
        
        self.print_stats()
        
        print("\nГотово! Можете запустить скрипт очистки clean_texts.py для обработки HTML.")

def main():
    if len(sys.argv) < 2:
        print("Использование: python simple_crawler.py config.yaml")
        sys.exit(1)
    
    crawler = Crawler(sys.argv[1])
    crawler.run()

if __name__ == "__main__":
    main()