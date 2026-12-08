#ifndef LIST_H
#define LIST_H

#include <stddef.h>

/*
 * Intrusive doubly linked list. A zeroed list is empty, and a node can be on
 * one list at a time.
 */
struct list_node_t {
    struct list_node_t *prev;
    struct list_node_t *next;
};

struct list_t {
    struct list_node_t *first;
    struct list_node_t *last;
};

#define list_entry(node, type, member) \
    ((type *)((char *)(node) - offsetof(type, member)))

/* A null pos appends. */
static inline void list_insert_before(struct list_t *list,
                                      struct list_node_t *pos,
                                      struct list_node_t *node)
{
    node->next = pos;
    node->prev = pos ? pos->prev : list->last;
    if (node->prev)
        node->prev->next = node;
    else
        list->first = node;
    if (pos)
        pos->prev = node;
    else
        list->last = node;
}

static inline void list_push_front(struct list_t *list,
                                   struct list_node_t *node)
{
    list_insert_before(list, list->first, node);
}

static inline void list_push_back(struct list_t *list, struct list_node_t *node)
{
    list_insert_before(list, NULL, node);
}

static inline void list_remove(struct list_t *list, struct list_node_t *node)
{
    if (node->prev)
        node->prev->next = node->next;
    else
        list->first = node->next;
    if (node->next)
        node->next->prev = node->prev;
    else
        list->last = node->prev;
    node->prev = NULL;
    node->next = NULL;
}

#endif
