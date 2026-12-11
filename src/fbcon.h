#ifndef FBCON_H
#define FBCON_H

#include <stddef.h>

struct fb_t;

void fbcon_init(void);

void fbcon_write(const char *buf, size_t len);

void fbcon_pause(struct fb_t *fb);
void fbcon_resume(struct fb_t *fb);

void fbcon_hold(void);
void fbcon_release(void);

void fbcon_print(void);

struct task_t;
int fbcon_owns(const struct task_t *t);

#endif
