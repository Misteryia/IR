#ifndef RUSSIAN_STEMMER_H
#define RUSSIAN_STEMMER_H

#define MAX_WORD_LENGTH 256

#ifdef __cplusplus
extern "C" {
#endif

const char* stem_russian(const char* word, char* output);

#ifdef __cplusplus
}
#endif

#endif