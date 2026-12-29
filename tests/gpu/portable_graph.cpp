#include "engine/portable_graph.h"

#include <cstdio>
#include <cstdlib>

namespace {
using namespace freej_ops;
constexpr auto cpu = GraphKind::cpu;
constexpr auto gpu = GraphKind::supported;
constexpr GraphCapacity limits{16};

void check(bool pass, const char *description) {
  if (!pass) {
    std::fprintf(stderr, "%s\n", description);
    std::exit(1);
  }
}

void fork() {
  constexpr unsigned from_source[]{0}, from_branch[]{1}, join[]{2, 3};
  const GraphNode nodes[]{
    {{}, 16, cpu},
    {from_source, 16, gpu, Observation::output},
    {from_branch, 16, gpu},
    {from_branch, 16, gpu, Observation::none, true},
    {join, 16, gpu}
  };
  const auto plan = plan_graph(nodes, true, limits);
  check(plan.status == GraphStatus::gpu && plan.gpu_nodes == 4, "fork placement");
  check(plan.uploads == 1 && plan.upload_bytes == 16 && plan.steps[0].upload, "fork upload bytes");
  check(plan.materializations == 1 && plan.download_bytes == 16 && plan.steps[1].materialize &&
        !plan.steps[4].materialize, "fork observation");
  check(plan.steps[1].uses == 2 && plan.steps[1].last_use == 5 && plan.steps[2].last_use == 4 &&
        plan.steps[4].last_use == 5, "fork lifetime");
  check(plan.payload_bytes == 128, "fork payload with scratch and download");
}

void repeated() {
  constexpr unsigned repeated_source[]{0, 0}, repeated_output[]{1, 1};
  const GraphNode nodes[]{{{}, 32, cpu}, {repeated_source, 32, gpu}, {repeated_output, 32, gpu}};
  const auto plan = plan_graph(nodes, false, limits);
  check(plan.status == GraphStatus::gpu && plan.gpu_nodes == 2, "repeated placement");
  check(plan.steps[0].uses == 2 && plan.steps[1].uses == 2 && plan.steps[1].last_use == 2,
        "lost repeated edges");
  check(plan.uploads == 1 && plan.upload_bytes == 32, "repeated input must upload once");
  check(plan.materializations == 1 && plan.download_bytes == 32 && plan.steps[2].materialize,
        "sample must materialize the result");
  check(plan.payload_bytes == 160, "repeated payload bytes");
}

void cpu_sink() {
  constexpr unsigned from_first[]{0}, from_second[]{1, 1}, from_cpu[]{2};
  GraphNode nodes[]{{{}, 8, gpu}, {from_first, 8, gpu}, {from_second, 8, cpu}, {from_cpu, 8, gpu}};
  auto plan = plan_graph(nodes, false, limits);
  check(plan.status == GraphStatus::gpu && plan.gpu_nodes == 2 && !plan.steps[2].gpu && !plan.steps[3].gpu,
        "CPU barrier must split two GPU groups");
  check(plan.uploads == 0 && plan.materializations == 1 && plan.steps[1].materialize &&
        plan.download_bytes == 8 && plan.payload_bytes == 24, "repeated CPU observation must download once");
  plan = plan_graph(nodes, true, limits);
  check(plan.status == GraphStatus::gpu && plan.gpu_nodes == 3 && plan.steps[3].gpu &&
        plan.steps[2].upload && plan.upload_bytes == 8 && plan.payload_bytes == 48,
        "presented GPU output must upload the CPU barrier once");
  nodes[1].kind = GraphKind::unsupported;
  plan = plan_graph(nodes, false, limits);
  check(plan.status == GraphStatus::unsupported && plan.gpu_nodes == 0, "unsupported member must disable its group");
  plan = plan_graph(nodes, true, limits);
  check(plan.status == GraphStatus::gpu && plan.gpu_nodes == 1 && plan.steps[3].gpu &&
        plan.uploads == 1 && plan.materializations == 0, "unsupported group poisoned a separate component");
}

void stale() {
  constexpr unsigned invalid[]{5};
  const GraphNode nodes[]{{{}, 16, gpu}, {invalid, 16, gpu}};
  const auto plan = plan_graph(nodes, false, limits);
  check(plan.status == GraphStatus::stale_input && plan.gpu_nodes == 0 && plan.uploads == 0,
        "out-of-graph handle accepted");
}

void cycle() {
  constexpr unsigned first[]{1}, second[]{0}, self[]{0};
  const GraphNode nodes[]{{first, 16, gpu}, {second, 16, gpu}};
  const GraphNode self_cycle[]{{self, 16, gpu}};
  const auto plan = plan_graph(nodes, true, limits);
  check(plan.status == GraphStatus::invalid_order && plan.gpu_nodes == 0, "cycle accepted");
  check(plan_graph(self_cycle, true, limits).status == GraphStatus::invalid_order, "self cycle accepted");
}

void history() {
  const GraphNode nodes[]{{{}, 64, gpu}};
  GraphCapacity capacity{16};
  capacity.payload_bytes = 128;
  capacity.retained_bytes = 64;
  auto plan = plan_graph(nodes, true, capacity);
  check(plan.status == GraphStatus::gpu && plan.payload_bytes == 128 && plan.gpu_nodes == 1 &&
        plan.uploads == 0 && plan.materializations == 0, "no-clear history must stay charged and resident");
  capacity.payload_bytes = 127;
  plan = plan_graph(nodes, true, capacity);
  check(plan.status == GraphStatus::capacity && plan.payload_bytes == 128, "ignored retained history");
  capacity.retained_bytes = 0;
  plan = plan_graph(nodes, true, capacity);
  check(plan.status == GraphStatus::gpu && plan.payload_bytes == 64, "clear frame wrongly charged history");
}

void allocation() {
  constexpr unsigned source[]{0};
  const GraphNode nodes[]{{{}, 16, cpu}, {source, 16, gpu, Observation::none, true}};
  GraphCapacity capacity{2, 1, 64};
  auto plan = plan_graph(nodes, true, capacity);
  check(plan.status == GraphStatus::gpu && plan.payload_bytes == 64 && plan.upload_bytes == 16,
        "exact capacity rejected");
  capacity.payload_bytes = 63;
  check(plan_graph(nodes, true, capacity).status == GraphStatus::capacity, "accepted over-budget graph");
  capacity.payload_bytes = 64;
  capacity.uploads = 0;
  check(plan_graph(nodes, true, capacity).status == GraphStatus::capacity, "accepted blocked upload slot");
  capacity.nodes = 1;
  check(plan_graph(nodes, true, capacity).status == GraphStatus::node_limit, "ignored graph node capacity");
  const GraphNode huge[]{{{}, std::numeric_limits<std::uint64_t>::max(), gpu, Observation::none, true}};
  check(plan_graph(huge, true, limits).status == GraphStatus::size_overflow, "wrapped resource cost");
}
}

int main(int argc, char **argv) {
  if (argc != 2) return 2;
  const std::string_view name = argv[1];
  if (name == "fork") fork();
  else if (name == "repeated") repeated();
  else if (name == "cpu-sink") cpu_sink();
  else if (name == "stale") stale();
  else if (name == "cycle") cycle();
  else if (name == "history") history();
  else if (name == "allocation") allocation();
  else return 2;
  std::printf("portable graph %s passed\n", argv[1]);
}
