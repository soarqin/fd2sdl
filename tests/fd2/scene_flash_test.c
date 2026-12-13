/* 第 26 关 sub_250CC @0x250cc → sub_25052 @0x25052。
 * 逐个遍历运行期图的出口，第二个参数是每级毫秒数，亮度每次只减一。 */
#include "fd2/static_data.h"
#include <stdio.h>
#include <string.h>

static int step(const fd2_static_flow *flow, int *pc, const char *op, int value) {
    const fd2_static_flow_node *node = fd2_static_flow_at(flow, *pc);
    if (!node || strcmp(node->op, op) || node->views != (FD2_FLOW_LOGIC | FD2_FLOW_PRESENT))
        return -1;
    if (!strcmp(op, "palette_add")) {
        if (node->args[0] != 0 || node->args[1] != 255 || node->args[2] != value) return -1;
    } else if (node->args[0] != value) return -1;
    int error = fd2_static_flow_edge(flow, node, FD2_FLOW_ERROR);
    if (error < 0 || strcmp(flow->nodes[error].op, "fail")) return -1;
    *pc = fd2_static_flow_edge(flow, node, FD2_FLOW_NEXT);
    return *pc < 0 ? -1 : 0;
}

int main(void) {
    static const int interval[] = {5, 4, 3, 2, 2, 2};
    static const int pause_ms[] = {0, 500, 250, 100, 50, 0};
    const fd2_static_flow *flow = fd2_static_flow_lookup("stage", "stage.victory.026");
    if (!flow) return 1;
    int pc = -1;
    for (int i = 0; i < flow->count; ++i) {
        if (!strcmp(flow->nodes[i].op, "text") && flow->nodes[i].args[0] == 11) {
            if (pc != -1) return 1;
            pc = i;
        }
    }
    if (step(flow, &pc, "text", 11)) return 1;
    for (int pass = 0; pass < 6; ++pass) {
        for (int level = 80; level >= 0; --level) {
            if (step(flow, &pc, "palette_add", level) || step(flow, &pc, "delay", interval[pass])) {
                fprintf(stderr, "flash %d level %d at node %d\n", pass, level, pc);
                return 1;
            }
        }
        if (pass == 0 && step(flow, &pc, "text", 12)) return 1;
        if (pause_ms[pass] && step(flow, &pc, "delay", pause_ms[pass])) return 1;
    }
    if (strcmp(flow->nodes[pc].op, "bank80_validate")) return 1;
    puts("stage 26: 486 palette writes, 490 waits, dialogue 12 and transition passed");
    return 0;
}
