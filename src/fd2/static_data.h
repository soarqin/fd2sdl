/* 冷流程的唯一已生成实例；不拥有session、存档或任何资源句柄。 */
#ifndef FD2_STATIC_DATA_H
#define FD2_STATIC_DATA_H
#include "common/static_flow.h"
const fd2_static_flow *fd2_static_flow_lookup(const char *domain, const char *id);
#ifdef FD2SDL_TEST_FLOW_TRACE
/* 只给测试构建记录实际选择，原始查询和流程游标不变。 */
int fd2_test_flow_edge(const fd2_static_flow *, const fd2_static_flow_node *, unsigned, const char *);
#define fd2_static_flow_edge(f, n, p) fd2_test_flow_edge((f), (n), (p), __func__)
#endif
#endif
