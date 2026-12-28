#ifndef PS5SYNC_NET_SOCK_H
#define PS5SYNC_NET_SOCK_H
#include <stddef.h>

/* Connexion TCP simple (sockets POSIX + resolveur PS5 en natif). */
int net_tcp_connect(const char *host, int port);
int net_send_all(int fd, const void *data, size_t len);

/* Analyse une adresse de distant de type url/hote[:port][/chemin].
 * Le chemin de base est celui de l'URL s'il existe, sinon prefix. */
void remote_parse_endpoint(const char *url, int default_port, const char *prefix,
                           char *host, size_t hostsz, int *port, char *base, size_t basesz);

#endif
