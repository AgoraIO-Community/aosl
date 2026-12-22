#include <stdio.h>
#include <unistd.h>
#include <fcntl.h>
#include <hal/aosl_hal_socket.h>
#include <hal/aosl_hal_errno.h>
#include <api/aosl_log.h>
#include <api/aosl_mpq_net.h>
#include <lwip/sockets.h>
#include <lwip/netdb.h>
#include "lwip/netif.h"
#include "esp_netif.h"

static int conv_domain_to_os(enum aosl_socket_domain domain)
{
	switch (domain) {
	case AOSL_AF_UNSPEC:
		return AF_UNSPEC;
	case AOSL_AF_INET:
		return AF_INET;
	case AOSL_AF_INET6:
		return AF_INET6;
	default:
		return AF_UNSPEC;
	}
}

static int conv_type_to_os(enum aosl_socket_type type)
{
	switch (type) {
	case AOSL_SOCK_STREAM:
		return SOCK_STREAM;
	case AOSL_SOCK_DGRAM:
		return SOCK_DGRAM;
	default:
		return -1;
	}
}

static int conv_proto_to_os(enum aosl_socket_proto proto)
{
	switch (proto) {
	case AOSL_IPPROTO_TCP:
		return IPPROTO_TCP;
	case AOSL_IPPROTO_UDP:
		return IPPROTO_UDP;
	case AOSL_IPPROTO_AUTO:
		return 0;
	default:
		return 0;
	}
}

static void conv_addr_to_os(const aosl_sockaddr_t *ah_addr, struct sockaddr *os_addr)
{
	switch (ah_addr->sa_family) {
	case AOSL_AF_INET: {
		struct sockaddr_in *v4 = (struct sockaddr_in *)os_addr;
		v4->sin_family = AF_INET;
		v4->sin_port = ah_addr->sa_port;
		v4->sin_addr.s_addr = ah_addr->sin_addr;
		break;
	}
	case AOSL_AF_INET6: {
		struct sockaddr_in6 *v6 = (struct sockaddr_in6 *)os_addr;
		v6->sin6_family = AF_INET6;
		v6->sin6_port = ah_addr->sa_port;
		v6->sin6_flowinfo = ah_addr->sin6_flowinfo;
		v6->sin6_scope_id = ah_addr->sin6_scope_id;
		memcpy(&v6->sin6_addr, &ah_addr->sin6_addr, 16);
		break;
	}
	default:
		return;
	}
}

static void conv_addr_to_aosl(const struct sockaddr *os_addr, aosl_sockaddr_t *ah_addr)
{
	if (!os_addr || !ah_addr) {
		return;
	}
	switch (os_addr->sa_family) {
	case AF_INET: {
		const struct sockaddr_in *v4 = (const struct sockaddr_in *)os_addr;
		ah_addr->sa_family = AOSL_AF_INET;
		ah_addr->sa_port = v4->sin_port;
		ah_addr->sin_addr = v4->sin_addr.s_addr;
		break;
	}
	case AF_INET6: {
		const struct sockaddr_in6 *v6 = (const struct sockaddr_in6 *)os_addr;
		ah_addr->sa_family = AOSL_AF_INET6;
		ah_addr->sa_port = v6->sin6_port;
		ah_addr->sin6_flowinfo = v6->sin6_flowinfo;
		ah_addr->sin6_scope_id = v6->sin6_scope_id;
		memcpy(&ah_addr->sin6_addr, &v6->sin6_addr, 16);
		break;
	}
	default:
		return;
	}
}

static int get_addrlen(int af)
{
	switch (af) {
	case AF_INET:
		return sizeof(struct sockaddr_in);
	case AF_INET6:
		return sizeof(struct sockaddr_in6);
	default:
		return -1;
	}
}

aosl_fd_t aosl_hal_sk_socket(enum aosl_socket_domain domain, enum aosl_socket_type type, enum aosl_socket_proto protocol)
{
	int n_domain = conv_domain_to_os(domain);
	int n_type = conv_type_to_os(type);
	int n_proto = conv_proto_to_os(protocol);
	int fd = lwip_socket(n_domain, n_type, n_proto);
	if (fd < 0) {
		return AOSL_INVALID_FD;
	}
	return (aosl_fd_t)fd;
}

int aosl_hal_sk_bind(int sockfd, const aosl_sockaddr_t *addr)
{
	struct sockaddr_in6 com_addr = { 0 };
	struct sockaddr *n_addr = (struct sockaddr *)&com_addr;
	int af = conv_domain_to_os(addr->sa_family);
	socklen_t addrlen = get_addrlen(af);
	conv_addr_to_os(addr, n_addr);
	int ret = lwip_bind(sockfd, n_addr, addrlen);
	if (ret < 0) {
		int orig_errno = errno;
		ret = aosl_hal_errno_convert(orig_errno);
		AOSL_LOG_ERR("bind errno convert: %d -> %d", orig_errno, ret);
		return ret;
	}
	return 0;
}

int aosl_hal_sk_bind_device(int sockfd, const char *if_name)
{
	struct ifreq ifr;
	memset(&ifr, 0, sizeof(ifr));
	strncpy(ifr.ifr_name, if_name, sizeof(ifr.ifr_name) - 1);
	int ret = lwip_setsockopt(sockfd, SOL_SOCKET, SO_BINDTODEVICE, (void *)&ifr, sizeof(ifr));
	if (ret < 0) {
		int orig_errno = errno;
		ret = aosl_hal_errno_convert(orig_errno);
		AOSL_LOG_ERR("setsockopt(SO_BINDTODEVICE) errno convert: %d -> %d", orig_errno, ret);
		return ret;
	}
	return 0;
}

int aosl_hal_sk_set_dscp(aosl_fd_t sockfd, enum aosl_socket_domain domain, uint8_t dscp)
{
	int traffic_class = ((int)dscp) << 2;
	int level = 0;
	int optname = 0;

	switch (domain) {
	case AOSL_AF_INET:
		level = IPPROTO_IP;
		optname = IP_TOS;
		break;
	case AOSL_AF_INET6:
#if LWIP_IPV6 && defined(IPV6_TCLASS)
		level = IPPROTO_IPV6;
		optname = IPV6_TCLASS;
		break;
#else
		return AOSL_HAL_RET_EHAL;
#endif
	default:
		return AOSL_HAL_RET_EHAL;
	}

	int ret = lwip_setsockopt(sockfd, level, optname, &traffic_class, sizeof(traffic_class));
	if (ret < 0) {
		int orig_errno = errno;
		ret = aosl_hal_errno_convert(orig_errno);
		AOSL_LOG_ERR("setsockopt(dscp=%u, level=%d, opt=%d) errno convert: %d -> %d", dscp, level, optname, orig_errno, ret);
		return ret;
	}
	return 0;
}

int aosl_hal_sk_listen(int sockfd, int backlog)
{
	int ret = lwip_listen(sockfd, backlog);
	if (ret < 0) {
		int orig_errno = errno;
		ret = aosl_hal_errno_convert(orig_errno);
		if (ret == AOSL_HAL_RET_EHAL) {
			AOSL_LOG_ERR("listen errno convert: %d -> %d", orig_errno, ret);
		}
		return ret;
	}
	return 0;
}

aosl_fd_t aosl_hal_sk_accept(aosl_fd_t sockfd, aosl_sockaddr_t *addr)
{
	struct sockaddr_in6 com_addr = { 0 };
	struct sockaddr *n_addr = (struct sockaddr *)&com_addr;
	socklen_t addrlen = sizeof(com_addr);
	int ret = lwip_accept(sockfd, n_addr, &addrlen);
	if (ret < 0) {
		int orig_errno = errno;
		int hal_err = aosl_hal_errno_convert(orig_errno);
		if (hal_err == AOSL_HAL_RET_EHAL) {
			AOSL_LOG_ERR("accept errno convert: %d -> %d", orig_errno, hal_err);
		}
		return AOSL_INVALID_FD;
	} else {
		conv_addr_to_aosl(n_addr, addr);
	}
	return (aosl_fd_t)ret;
}

int aosl_hal_sk_connect(int sockfd, const aosl_sockaddr_t *addr)
{
	struct sockaddr_in6 com_addr = { 0 };
	struct sockaddr *n_addr = (struct sockaddr *)&com_addr;
	int af = conv_domain_to_os(addr->sa_family);
	socklen_t addrlen = get_addrlen(af);
	conv_addr_to_os(addr, n_addr);
	int ret = lwip_connect(sockfd, n_addr, addrlen);
	if (ret < 0) {
		int orig_errno = errno;
		ret = aosl_hal_errno_convert(orig_errno);
		if (ret == AOSL_HAL_RET_EHAL) {
			AOSL_LOG_ERR("connect errno convert: %d -> %d", orig_errno, ret);
		}
		return ret;
	}
	return 0;
}

int aosl_hal_sk_close(int sockfd)
{
	return close(sockfd);
}

int aosl_hal_sk_send(int sockfd, const void *buf, size_t len, int flags)
{
	int ret = lwip_send(sockfd, buf, len, flags);
	if (ret < 0) {
		int orig_errno = errno;
		ret = aosl_hal_errno_convert(orig_errno);
		if (ret == AOSL_HAL_RET_EHAL) {
			AOSL_LOG_ERR("send errno convert: %d -> %d", orig_errno, ret);
		}
		return ret;
	}
	return ret;
}

int aosl_hal_sk_recv(int sockfd, void *buf, size_t len, int flags)
{
	int ret = lwip_recv(sockfd, buf, len, flags);
	if (ret < 0) {
		int orig_errno = errno;
		ret = aosl_hal_errno_convert(orig_errno);
		if (ret == AOSL_HAL_RET_EHAL) {
			AOSL_LOG_ERR("recv errno convert: %d -> %d", orig_errno, ret);
		}
		return ret;
	}
	return ret;
}

int aosl_hal_sk_sendto(int sockfd, const void *buffer, size_t length, int flags, const aosl_sockaddr_t *dest_addr)
{
	struct sockaddr_in6 com_addr = { 0 };
	struct sockaddr *n_dest_addr = (struct sockaddr *)&com_addr;
	int af = conv_domain_to_os(dest_addr->sa_family);
	socklen_t addrlen = get_addrlen(af);
	conv_addr_to_os(dest_addr, n_dest_addr);
	int ret = lwip_sendto(sockfd, buffer, length, flags, n_dest_addr, addrlen);
	if (ret < 0) {
		int orig_errno = errno;
		/* ESP-IDF reports ENOMEM when the network driver runs out of TX buffers. */
		if (orig_errno == ENOMEM || orig_errno == ENOBUFS)
			return AOSL_HAL_RET_EAGAIN;
		ret = aosl_hal_errno_convert(orig_errno);
		if (ret == AOSL_HAL_RET_EHAL) {
			AOSL_LOG_ERR("sendto errno convert: %d -> %d", orig_errno, ret);
		}
		return ret;
	}
	return ret;
}

int aosl_hal_sk_recvfrom(int sockfd, void *buffer, size_t length, int flags, aosl_sockaddr_t *src_addr)
{
	struct sockaddr_in6 com_addr = { 0 };
	struct sockaddr *n_src_addr = (struct sockaddr *)&com_addr;
	socklen_t addrlen = sizeof(com_addr);
	int ret = lwip_recvfrom(sockfd, buffer, length, flags, n_src_addr, &addrlen);
	if (ret < 0) {
		int orig_errno = errno;
		ret = aosl_hal_errno_convert(orig_errno);
		if (ret == AOSL_HAL_RET_EHAL) {
			AOSL_LOG_ERR("recvfrom errno convert: %d -> %d", orig_errno, ret);
		}
		return ret;
	} else {
		conv_addr_to_aosl(n_src_addr, src_addr);
	}
	return ret;
}

int aosl_hal_sk_read(int sockfd, void *buf, size_t count)
{
	int ret = lwip_read(sockfd, buf, count);
	if (ret < 0) {
		int orig_errno = errno;
		ret = aosl_hal_errno_convert(orig_errno);
		if (ret == AOSL_HAL_RET_EHAL) {
			AOSL_LOG_ERR("read errno convert: %d -> %d", orig_errno, ret);
		}
		return ret;
	}
	return ret;
}

int aosl_hal_sk_write(int sockfd, const void *buf, size_t count)
{
	int ret = lwip_write(sockfd, buf, count);
	if (ret < 0) {
		int orig_errno = errno;
		ret = aosl_hal_errno_convert(orig_errno);
		if (ret == AOSL_HAL_RET_EHAL) {
			AOSL_LOG_ERR("write errno convert: %d -> %d", orig_errno, ret);
		}
		return ret;
	}
	return ret;
}

int aosl_hal_sk_set_nonblock(int sockfd)
{
	int oflags = fcntl(sockfd, F_GETFL);
	if (oflags < 0) {
		return -1;
	}
	oflags |= O_NONBLOCK;
	int err = lwip_fcntl(sockfd, F_SETFL, oflags);
	if (err < 0) {
		return -1;
	}

	return 0;
}

int aosl_hal_sk_get_sockname(int sockfd, aosl_sockaddr_t *addr)
{
	struct sockaddr_in6 com_addr = { 0 };
	struct sockaddr *n_addr = (struct sockaddr *)&com_addr;
	socklen_t addrlen = sizeof(com_addr);
	int err = getsockname(sockfd, n_addr, &addrlen);
	if (err == 0) {
		conv_addr_to_aosl(n_addr, addr);
	}
	return err;
}

int aosl_hal_gethostbyname(const char *hostname, aosl_sockaddr_t *addrs, int addr_count)
{
	struct addrinfo *res = NULL;
	int count = 0;
	struct addrinfo hints = {
		.ai_flags = AI_ADDRCONFIG,
		.ai_family = AF_UNSPEC,
		.ai_socktype = SOCK_DGRAM,
		.ai_protocol = IPPROTO_UDP,
		.ai_addrlen = 0,
		.ai_addr = NULL,
		.ai_canonname = NULL,
		.ai_next = NULL,
	};

	int err = getaddrinfo(hostname, NULL, &hints, &res);
	if (err != 0) {
		return 0;
	}

	struct addrinfo *ai = NULL;
	for (ai = res; ai != NULL && count < addr_count; ai = ai->ai_next) {
		if (ai->ai_addr == NULL || ai->ai_addrlen == 0) continue;
		switch (ai->ai_family) {
		case AF_INET:
		case AF_INET6:
			conv_addr_to_aosl(ai->ai_addr, &addrs[count]);
			count++;
			break;
		default:
			break;
		}
	}

	if (res != NULL) {
		freeaddrinfo(res);
	}

	return count;
}

#if AOSL_HAL_HAVE_GETIFADDRS
#include <hal/aosl_hal_memory.h>
#include <string.h>

static aosl_ifaddrs_t *aosl_hal_ifaddr_alloc (const char *name)
{
    struct ifaddr_node {
        aosl_ifaddrs_t iface;
        aosl_sockaddr_t address;
    };
    size_t name_size = strlen(name) + 1;
    struct ifaddr_node *node = aosl_hal_calloc(1, sizeof(*node) + name_size);
    if (node == NULL)
        return NULL;
    node->iface.ifa_name = (char *)(node + 1);
    memcpy(node->iface.ifa_name, name, name_size);
    node->iface.ifa_addr = &node->address;
    return &node->iface;
}

void aosl_hal_freeifaddrs(aosl_ifaddrs_t *ifa)
{
    while (ifa != NULL) {
        aosl_ifaddrs_t *next = ifa->ifa_next;
        aosl_hal_free(ifa);
        ifa = next;
    }
}

/* Copy interface addresses on the TCP/IP task while the list is stable */
static esp_err_t snapshot_interfaces(void *context)
{
    aosl_ifaddrs_t **tail = context;
    for (esp_netif_t *iface = esp_netif_next_unsafe(NULL); iface; iface = esp_netif_next_unsafe(iface)) {
        if (!esp_netif_is_netif_up(iface)) continue;
        const char *name = esp_netif_get_ifkey(iface);
        if (name == NULL) name = "";
        esp_netif_ip_info_t ipv4;
        if (esp_netif_get_ip_info(iface, &ipv4) == ESP_OK && ipv4.ip.addr) {
            aosl_ifaddrs_t *entry = aosl_hal_ifaddr_alloc (name);
            if (!entry) return ESP_ERR_NO_MEM;
            entry->ifa_addr->sa_family = AOSL_AF_INET;
            entry->ifa_addr->sin_addr = ipv4.ip.addr;
            entry->ifa_flags = AOSL_IFF_RUNNING;
            if (((const uint8_t *)&ipv4.ip.addr)[0] == 127) entry->ifa_flags |= AOSL_IFF_LOOPBACK;
            *tail = entry;
            tail = &entry->ifa_next;
        }
#if LWIP_IPV6
        esp_ip6_addr_t ipv6[LWIP_IPV6_NUM_ADDRESSES];
        int count = esp_netif_get_all_ip6(iface, ipv6);
        for (int n = 0; n < count; ++n) {
            static const uint8_t loopback[16] = {[15] = 1};
            aosl_ifaddrs_t *entry = aosl_hal_ifaddr_alloc (name);
            if (!entry) return ESP_ERR_NO_MEM;
            entry->ifa_addr->sa_family = AOSL_AF_INET6;
            memcpy(entry->ifa_addr->sin6_addr, ipv6[n].addr, sizeof(entry->ifa_addr->sin6_addr));
            entry->ifa_flags = AOSL_IFF_RUNNING;
            if (memcmp(entry->ifa_addr->sin6_addr, loopback, sizeof(loopback)) == 0)
                entry->ifa_flags |= AOSL_IFF_LOOPBACK;
            *tail = entry;
            tail = &entry->ifa_next;
        }
#endif
    }
    return ESP_OK;
}

int aosl_hal_getifaddrs(aosl_ifaddrs_t **ifap)
{
    if (ifap == NULL) return -1;
    *ifap = NULL;
    aosl_ifaddrs_t *list = NULL;
    if (esp_netif_tcpip_exec(snapshot_interfaces, &list) != ESP_OK) {
        aosl_hal_freeifaddrs(list);
        return -1;
    }
    *ifap = list;
    return 0;
}
#endif
