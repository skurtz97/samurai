/* Modified for z/OS C23 fork; see LICENSE for copyright details. */
#ifndef SAMU_LOG_H
#define SAMU_LOG_H

struct node;

void loginit(const char *);
void logclose(void);
void logrecord(struct node *);

#endif /* SAMU_LOG_H */
