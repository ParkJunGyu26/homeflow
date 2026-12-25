#pragma once
#include <cstdio>
#include <cstdlib>
#define CHECK(condition)                                    \
  do {                                                      \
    if (!(condition)) {                                     \
      printf("FAILED line %d: %s\n", __LINE__, #condition); \
      exit(1);                                              \
    }                                                       \
  } while (0)
