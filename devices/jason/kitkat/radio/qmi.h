#ifndef JASON_QMI_H
#define JASON_QMI_H
#include <stddef.h>
#include <stdint.h>

struct jq_reply { unsigned char bytes[4096]; size_t size; };
struct jq_sim {
    unsigned primary, slot, app, card, app_type, app_state;
    unsigned upin, pin1, pin2, pin1_replaced, aid_size;
    unsigned char aid[32];
};
struct jq_network {
    unsigned registration, cs, ps, technology, roaming;
    char numeric[7], name[128];
};
unsigned jq_u16(const unsigned char *p);
int jq_validate(const unsigned char *p, size_t n, unsigned message);
int jq_validate_result(const unsigned char *p, size_t n, unsigned message);
const unsigned char *jq_tlv(const struct jq_reply *r, unsigned type, size_t *size);
int jq_sim_parse(const struct jq_reply *r, struct jq_sim *sim);
int jq_network_parse(const struct jq_reply *r, struct jq_network *net);
int jq_query(unsigned service, unsigned message, const unsigned char *data,
             size_t size, struct jq_reply *reply);
int jq_query_result(unsigned service, unsigned message, const unsigned char *data,
                    size_t size, struct jq_reply *reply);
/* A single owner must serialize access to each long-lived link. */
enum jq_failure {
    JQ_FAILURE_NONE = 0,
    JQ_FAILURE_ARGUMENT,
    JQ_FAILURE_NOT_READY,
    JQ_FAILURE_REGISTRY_OPEN,
    JQ_FAILURE_REGISTRY_FORMAT,
    JQ_FAILURE_SERVICE_MISSING,
    JQ_FAILURE_SERVICE_DUPLICATE,
    JQ_FAILURE_SOCKET,
    JQ_FAILURE_SEND,
    JQ_FAILURE_CLOCK,
    JQ_FAILURE_POLL,
    JQ_FAILURE_RECEIVE,
    JQ_FAILURE_RESPONSE_TIMEOUT,
    JQ_FAILURE_INDICATION_TIMEOUT,
    JQ_FAILURE_INDICATION_INVALID
};
struct jq_link {
    int fd;
    unsigned transaction, service;
    uint32_t node, port;
    enum jq_failure failure;
    int system_error;
};
const char *jq_failure_name(enum jq_failure failure);
typedef void (*jq_indication_fn)(const struct jq_reply *, void *);
typedef int (*jq_indication_match_fn)(const struct jq_reply *, void *);
int jq_validate_reply(const unsigned char *, size_t, unsigned, unsigned);
int jq_validate_indication(const unsigned char *, size_t);
int jq_validate_request(const unsigned char *, size_t);
int jq_link_open(unsigned, struct jq_link *);
void jq_link_close(struct jq_link *);
int jq_link_send_raw(struct jq_link *, const unsigned char *, size_t);
int jq_link_receive_raw(struct jq_link *, struct jq_reply *);
int jq_link_exchange(struct jq_link *, unsigned, const unsigned char *, size_t,
                     struct jq_reply *, jq_indication_fn, void *);
int jq_link_poll(struct jq_link *, jq_indication_fn, void *);
int jq_link_wait_indication(struct jq_link *, unsigned, unsigned,
                            jq_indication_match_fn, void *);
int jq_mode(void);
int jq_set_power(int on);
int jq_activate(const struct jq_sim *sim);
#endif
