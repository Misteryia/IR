#!/usr/bin/env python3

import pymongo
from collections import Counter
import csv
import re
import matplotlib.pyplot as plt
import numpy as np
import sys
from typing import Dict, List, Tuple

class ZipfAnalyzer:
    def __init__(self, mongo_uri="mongodb://localhost:27017", db_name="lab_corpus"):
        self.client = pymongo.MongoClient(mongo_uri)
        self.db = self.client[db_name]
        self.collection = self.db["documents_clean"]
        
    def tokenize_russian(self, text: str) -> List[str]:
        words = re.findall(r'[а-яА-ЯёЁa-zA-Z0-9]+', text)
        return [w.lower() for w in words if len(w) >= 2]
    
    def count_word_frequencies(self, limit_docs: int = None) -> Counter:
        counter = Counter()
        
        query = {}
        if limit_docs:
            docs = self.collection.find({}, {"clean_text": 1}).limit(limit_docs)
        else:
            docs = self.collection.find({}, {"clean_text": 1})
        
        total_docs = self.collection.count_documents({})
        processed = 0
        
        print(f"Обработка {total_docs if not limit_docs else limit_docs} документов...")
        
        for doc in docs:
            text = doc.get("clean_text", "")
            if text:
                words = self.tokenize_russian(text)
                counter.update(words)
            
            processed += 1
            if processed % 100 == 0:
                print(f"  Обработано: {processed}/{total_docs if not limit_docs else limit_docs}")
        
        return counter
    
    def save_zipf_csv(self, counter: Counter, filename: str = "zipf.csv", max_words: int = 200000):
        sorted_words = counter.most_common(max_words)
        
        with open(filename, 'w', encoding='utf-8', newline='') as f:
            writer = csv.writer(f)
            writer.writerow(['rank', 'word', 'frequency'])
            
            for rank, (word, freq) in enumerate(sorted_words, 1):
                writer.writerow([rank, word, freq])
        
        print(f"Сохранено {len(sorted_words)} слов в {filename}")
        return sorted_words
    
    def plot_zipf(self, sorted_words: List[Tuple[str, int]], filename: str = "zipf_plot.png"):
        ranks = list(range(1, len(sorted_words) + 1))
        freqs = [freq for _, freq in sorted_words]
        
        log_ranks = np.log(ranks)
        log_freqs = np.log(freqs)
        
        coeffs = np.polyfit(log_ranks, log_freqs, 1)
        s = -coeffs[0]
        C = np.exp(coeffs[1])
        
        fitted_freqs = C / (np.array(ranks) ** s)
        
        plt.figure(figsize=(12, 8))
        
        plt.loglog(ranks, freqs, 'b.', markersize=2, label='Экспериментальные данные', alpha=0.5)
        
        plt.loglog(ranks, fitted_freqs, 'r-', linewidth=2, 
                  label=f'Аппроксимация: f = C/r^s\nC = {C:.2f}, s = {s:.3f}')
        
        plt.xlabel('Ранг слова (log)')
        plt.ylabel('Частота (log)')
        plt.title('Закон Ципфа для корпуса документов')
        plt.legend()
        plt.grid(True, alpha=0.3)
        
        textstr = f'Всего слов: {sum(freqs)}\nУникальных слов: {len(sorted_words)}'
        plt.text(0.02, 0.98, textstr, transform=plt.gca().transAxes,
                fontsize=10, verticalalignment='top',
                bbox=dict(boxstyle='round', facecolor='wheat', alpha=0.5))
        
        plt.tight_layout()
        plt.savefig(filename, dpi=150)
        plt.show()
        
        print(f"График сохранен в {filename}")
        print(f"Параметры закона Ципфа:")
        print(f"  C = {C:.2f}")
        print(f"  s = {s:.3f}")
        
        return s, C
    
    def print_top_words(self, sorted_words: List[Tuple[str, int]], n: int = 30):
        print(f"\nТоп-{n} самых частотных слов:")
        print("-" * 40)
        print(f"{'Ранг':<6} {'Слово':<20} {'Частота':<10}")
        print("-" * 40)
        
        for i, (word, freq) in enumerate(sorted_words[:n], 1):
            print(f"{i:<6} {word:<20} {freq:<10}")
    
    def analyze(self, limit_docs: int = None):
        print("=" * 60)
        print("АНАЛИЗ ЗАКОНА ЦИПФА")
        print("=" * 60)
        
        counter = self.count_word_frequencies(limit_docs)
        
        print(f"\nРезультаты подсчета:")
        print(f"  Всего слов (вхождений): {sum(counter.values())}")
        print(f"  Уникальных слов: {len(counter)}")
        
        sorted_words = self.save_zipf_csv(counter)
        
        self.print_top_words(sorted_words)
        
        s, C = self.plot_zipf(sorted_words)
        
        print("\n" + "=" * 60)
        print("ИНТЕРПРЕТАЦИЯ РЕЗУЛЬТАТОВ")
        print("=" * 60)
        
        if 0.8 < s < 1.2:
            print("✅ Закон Ципфа выполняется (s близок к 1)")
            print("   Корпус имеет естественное распределение слов")
        elif s < 0.8:
            print("⚠️  Показатель s меньше типичного")
            print("   Возможно, в корпусе много служебных слов или мало документов")
        else:
            print("⚠️  Показатель s больше типичного")
            print("   Возможно, корпус слишком специализированный")
        
        self.client.close()

def main():
    limit = None
    if len(sys.argv) > 1:
        try:
            limit = int(sys.argv[1])
            print(f"Анализ ограничен {limit} документами")
        except:
            print("Использование: python word_frequency.py [лимит_документов]")
            sys.exit(1)
    
    analyzer = ZipfAnalyzer()
    
    try:
        analyzer.analyze(limit_docs=limit)
    except KeyboardInterrupt:
        print("\nАнализ прерван пользователем")
    except Exception as e:
        print(f"Ошибка: {e}")

if __name__ == "__main__":
    main()