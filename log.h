/* Modified 2026 by Sean Kurtz for C23 and z/OS; see LICENSE for copyright
 * details. */
#ifndef SAMU_LOG_H
#define SAMU_LOG_H

struct node;

void loginit(const char *);
void logclose(void);
void logrecord(struct node *);

#endif /* SAMU_LOG_H */
