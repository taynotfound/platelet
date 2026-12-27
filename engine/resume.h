// Where films were stopped, for resume.js. See resume.c.
#include <stdbool.h>

// `file` is read, and written from then on while places may stay on the disk.
void resume_start(const char *file);
// Whether places outlast this run. Without, they are only kept in memory and the file is removed.
void resume_stays(bool stays);
// Answers one message of the script. What a private page says is kept apart, in memory. Free the answer.
char *resume_say(const char *message, bool alone);
// Forgets the places of films on `host` and below it, or all when it is NULL.
void resume_forget(const char *host);
// Forgets the film at one address, whatever stands behind its question mark. On YouTube that names the film.
void resume_forget_page(const char *url);
void resume_save(void);
