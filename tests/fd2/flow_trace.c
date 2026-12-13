/* 仅对执行中的关卡、事件、准备分支记一次所选出口。排除预检枚举。 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "static_data.h"
#undef fd2_static_flow_edge

int fd2_test_flow_edge(const fd2_static_flow *flow, const fd2_static_flow_node *node,
                       unsigned port, const char *caller) {
    int pc = fd2_static_flow_edge(flow, node, port);
    if (pc < 0 || !flow->id || !node->id || !node->op) return pc;
    unsigned alternatives = 0;
    for (unsigned i = 0; i < FD2_FLOW_ERROR; i++)
        if (node->edges[i] >= 0) alternatives++;
    if (alternatives < 2 && port != FD2_FLOW_ERROR) return pc;
    if (strcmp(caller, "common_event_advance") && strcmp(caller, "run_stage_logic") &&
        strcmp(caller, "fd2_field_game_result_query_flow") && strcmp(caller, "scene_flow_run_nodes") &&
        strcmp(caller, "prepare_service_execute")) return pc;

    /* 冷节点在进程内常驻。散列冲突只会多输出，不可把不同分支合并。 */
    typedef struct { const fd2_static_flow_node *node; const char *caller; unsigned mask; } entry;
#ifdef _MSC_VER
    static __declspec(thread) entry cache[4096];
#else
    static _Thread_local entry cache[4096];
#endif
    size_t index = ((uintptr_t)node / sizeof(*node)) % (sizeof(cache)/sizeof(cache[0]));
    entry *slot = &cache[index];
    if (slot->node != node || slot->caller != caller) {
        slot->node = node;
        slot->caller = caller;
        slot->mask = 0;
    }
    if (!(slot->mask & (1u << port))) {
        slot->mask |= 1u << port;
        fprintf(stderr, "FD2FLOW\t%s\t%s\t%s\t%s\t%u\t%s\n",
                caller, flow->id, node->id, node->op, port, flow->nodes[pc].id);
    }
    return pc;
}
