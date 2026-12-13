/* api.h — what marks MSF's public functions and tables.
 *
 * The library is built with every symbol hidden (-fvisibility=hidden) and its objects linked
 * into one before they are archived: what is not marked MSF_API is local to libmsf.a, so a
 * product's own names never meet the engines' (a `visit` of its own, a `con`). */
#ifndef MSF_API_H
#define MSF_API_H

#if defined(__GNUC__) || defined(__clang__)
#define MSF_API __attribute__((visibility("default")))
#else
#define MSF_API
#endif

#endif
