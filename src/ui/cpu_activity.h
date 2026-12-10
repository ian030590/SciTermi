#pragma once
#include <algorithm>
#include <array>
#include <span>
#include <string>
#include <vector>

namespace sci {
struct CpuGraph {
    size_t first = 0, last = 0;
    std::string label;
    std::array<double, 48> history{};
};

inline void sampleCpuGraphs(std::vector<CpuGraph> &graphs, std::span<const double> cores, size_t sample) {
    graphs.resize(std::min<size_t>(4, cores.size()));
    for (size_t i = 0; i < graphs.size(); ++i) {
        auto &graph = graphs[i];
        size_t begin = i * cores.size() / graphs.size();
        size_t end = (i + 1) * cores.size() / graphs.size();
        if (graph.first != begin + 1 || graph.last != end) {
            graph.first = begin + 1;
            graph.last = end;
            graph.history.fill(-1);
        }
        if (cores.size() == 1)
            graph.label = "ALL CORES";
        else if (graph.first == graph.last)
            graph.label = "CORE " + std::to_string(graph.first);
        else
            graph.label = "CORES " + std::to_string(graph.first) + "-" + std::to_string(graph.last);

        double total = 0;
        for (double usage : cores.subspan(begin, end - begin)) {
            if (usage < 0) {
                total = -1;
                break;
            }
            total += usage;
        }
        graph.history[sample % graph.history.size()] = total < 0 ? -1 : total / (end - begin);
    }
}
}
