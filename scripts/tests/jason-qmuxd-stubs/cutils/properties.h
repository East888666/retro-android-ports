#ifndef CUTILS_PROPERTIES_H
#define CUTILS_PROPERTIES_H
#define PROPERTY_VALUE_MAX 92
int property_get(const char *, char *, const char *);
int property_set(const char *, const char *);
#endif
