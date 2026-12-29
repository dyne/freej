#pragma once

#include "portable_operations.h"
#include <span>
#include <vector>

namespace freej_ops {

enum class GraphKind { cpu, supported, unsupported };

struct GraphNode {
  // Indices within one prepared graph. The adapter resolves opaque handles
  // before planning. Inputs retain their order and may repeat.
  std::span<const unsigned> inputs;
  std::uint64_t bytes;
  GraphKind kind;
  Observation observation = Observation::none;
  bool scratch = false;
};

struct GraphCapacity {
  unsigned nodes;
  unsigned uploads = std::numeric_limits<unsigned>::max();
  std::uint64_t payload_bytes = std::numeric_limits<std::uint64_t>::max();
  // Device history kept for no-clear or other already-live payloads.
  std::uint64_t retained_bytes = 0;
  unsigned upload_copies = 2; // Texture and staging.
};

enum class GraphStatus { gpu, no_native, unsupported, next_consumer_cpu, empty,
                         node_limit, stale_input, invalid_order, size_overflow, capacity };

struct GraphStep {
  unsigned last_use = 0; // Graph size denotes an observation after the final step.
  std::size_t uses = 0; // Repeated edges count individually; observations are separate.
  bool gpu = false, upload = false, materialize = false;
};

struct GraphPlan {
  GraphStatus status = GraphStatus::empty;
  std::vector<GraphStep> steps;
  unsigned gpu_nodes = 0, uploads = 0, materializations = 0;
  // Logical transfer bytes, counted once per distinct node and direction.
  std::uint64_t upload_bytes = 0, download_bytes = 0;
  // All planned targets stay reserved through submission, including scratch,
  // download buffers, distinct upload allocations, and retained history.
  std::uint64_t payload_bytes = 0;
};

inline GraphPlan plan_graph(std::span<const GraphNode> nodes, bool present, GraphCapacity capacity) {
  GraphPlan plan;
  if (nodes.empty()) return plan;
  if (nodes.size() > capacity.nodes) {
    plan.status = GraphStatus::node_limit;
    return plan;
  }
  const auto count = unsigned(nodes.size());
  struct Component {
    unsigned parent = 0, size = 0;
    bool supported = true;
  };
  std::vector<Component> components(count);
  plan.steps.resize(count);
  const auto root = [&](unsigned node) {
    while (node != components[node].parent) node = components[node].parent;
    return node;
  };
  for (unsigned i = 0; i < count; ++i) {
    components[i].parent = i;
    plan.steps[i].last_use = i;
    for (const auto input : nodes[i].inputs) {
      if (input >= count) {
        plan.status = GraphStatus::stale_input;
        return plan;
      }
      if (input >= i) {
        plan.status = GraphStatus::invalid_order;
        return plan;
      }
      ++plan.steps[input].uses;
      plan.steps[input].last_use = i;
      if (nodes[i].kind != GraphKind::cpu && nodes[input].kind != GraphKind::cpu)
        components[root(i)].parent = root(input);
    }
  }

  bool has_native = false, has_unsupported = false;
  for (unsigned i = 0; i < count; ++i) {
    if (nodes[i].kind == GraphKind::cpu) continue;
    has_native = true;
    auto &component = components[root(i)];
    ++component.size;
    if (nodes[i].kind == GraphKind::unsupported) {
      has_unsupported = true;
      component.supported = false;
    }
  }
  const auto present_root = root(count - 1);
  for (unsigned i = 0; i < count; ++i) {
    const auto &component = components[root(i)];
    auto &step = plan.steps[i];
    const auto observed = nodes[i].observation == Observation::output ||
                          (i == count - 1 && !present);
    if (observed || i == count - 1) step.last_use = count;
    step.gpu = nodes[i].kind != GraphKind::cpu && component.supported &&
               (component.size >= 2 || (present && root(i) == present_root));
    step.materialize = step.gpu && observed;
    if (step.gpu) ++plan.gpu_nodes;
  }
  if (!plan.gpu_nodes) {
    plan.status = !has_native ? GraphStatus::no_native :
                  has_unsupported ? GraphStatus::unsupported : GraphStatus::next_consumer_cpu;
    return plan;
  }
  for (unsigned i = 0; i < count; ++i) {
    for (const auto input : nodes[i].inputs) {
      if (plan.steps[i].gpu && !plan.steps[input].gpu) plan.steps[input].upload = true;
      if (!plan.steps[i].gpu && plan.steps[input].gpu) plan.steps[input].materialize = true;
    }
  }

  const auto add = [](std::uint64_t &total, std::uint64_t bytes, unsigned copies = 1) {
    if (copies && bytes > (std::numeric_limits<std::uint64_t>::max() - total) / copies)
      return false;
    total += bytes * copies;
    return true;
  };
  plan.status = GraphStatus::size_overflow;
  plan.payload_bytes = capacity.retained_bytes;
  for (unsigned i = 0; i < count; ++i) {
    const auto &step = plan.steps[i];
    const auto bytes = nodes[i].bytes;
    if (step.gpu && !add(plan.payload_bytes, bytes, 1 + nodes[i].scratch + step.materialize)) return plan;
    if (step.upload) {
      ++plan.uploads;
      if (!add(plan.upload_bytes, bytes) || !add(plan.payload_bytes, bytes, capacity.upload_copies)) return plan;
    }
    if (step.materialize) {
      ++plan.materializations;
      if (!add(plan.download_bytes, bytes)) return plan;
    }
  }
  plan.status = (plan.uploads <= capacity.uploads && plan.payload_bytes <= capacity.payload_bytes)
      ? GraphStatus::gpu : GraphStatus::capacity;
  return plan;
}

}
