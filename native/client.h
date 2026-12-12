#pragma once
#include <stddef.h>
void seamless_start(void);
enum Action { SEND_FILE, SETTINGS, FORGET, OPEN_INBOX };
void seamless_action(int action, const char *path);
void ui_status(const char *text);
void ui_neighbor(const char *text, int online);
void ui_open_directory(const char *path);
void ui_run(void);
int seamless_candidate(size_t index, char *out, size_t capacity, unsigned char identity[32]);
void seamless_select(const unsigned char identity[32]);
void seamless_addresses(void);
