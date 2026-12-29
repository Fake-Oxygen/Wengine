// SHM subscriber tools: the built link_sample/link_fastread binaries against
// a live in-process publisher — argument handling, stopping rules, output.

#include "wengine/link/shm_publisher.hpp"

#include <array>
#include <cassert>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <poll.h>
#include <vector>

using namespace wengine;

namespace {

struct RunResult {
  int exit_code = -1;
  std::string out;
  std::string err;
  bool timed_out = false;
};

bool contains(const std::string &text, const std::string &needle) {
  return text.find(needle) != std::string::npos;
}

// Bounded child run: drains both pipes under a hard deadline; on expiry the
// child is killed and reaped, so a hung tool never outlives this test.
RunResult run_tool(const std::string &path, const std::vector<std::string> &args) {
  int out_pipe[2];
  int err_pipe[2];
  assert(::pipe(out_pipe) == 0 && ::pipe(err_pipe) == 0);
  const pid_t pid = ::fork();
  assert(pid >= 0);
  if (pid == 0) {
    ::dup2(out_pipe[1], STDOUT_FILENO);
    ::dup2(err_pipe[1], STDERR_FILENO);
    ::close(out_pipe[0]);
    ::close(out_pipe[1]);
    ::close(err_pipe[0]);
    ::close(err_pipe[1]);
    std::vector<char *> argv;
    argv.push_back(const_cast<char *>(path.c_str()));
    for (const std::string &a : args) {
      argv.push_back(const_cast<char *>(a.c_str()));
    }
    argv.push_back(nullptr);
    ::execv(path.c_str(), argv.data());
    ::_exit(127);
  }
  ::close(out_pipe[1]);
  ::close(err_pipe[1]);

  RunResult res;
  std::array<struct pollfd, 2> fds{};
  fds[0].fd = out_pipe[0];
  fds[0].events = POLLIN;
  fds[1].fd = err_pipe[0];
  fds[1].events = POLLIN;
  int open_count = 2;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (open_count > 0) {
    const int ready = ::poll(fds.data(), static_cast<nfds_t>(fds.size()), 100);
    if (ready < 0 && errno == EINTR) {
      continue;
    }
    assert(ready >= 0);
    if (ready == 0) {
      if (!res.timed_out && std::chrono::steady_clock::now() > deadline) {
        ::kill(pid, SIGKILL);
        res.timed_out = true;
      }
      continue;
    }
    for (std::size_t i = 0; i < fds.size(); ++i) {
      if (fds[i].fd < 0 || (fds[i].revents & (POLLIN | POLLHUP | POLLERR)) == 0) {
        continue;
      }
      char buf[4096];
      const ssize_t n = ::read(fds[i].fd, buf, sizeof(buf));
      if (n > 0) {
        (i == 0 ? res.out : res.err).append(buf, static_cast<std::size_t>(n));
      } else {
        ::close(fds[i].fd);
        fds[i].fd = -1;
        --open_count;
      }
    }
  }
  int status = 0;
  assert(::waitpid(pid, &status, 0) == pid);
  if (WIFEXITED(status)) {
    res.exit_code = WEXITSTATUS(status);
  }
  return res;
}

// Tool path from CTest ($<TARGET_FILE:...>), else the sibling of this binary.
std::string tool_path(int argc, char **argv, int index, const char *name) {
  if (argc > index) {
    return argv[index];
  }
  std::string self = argc > 0 ? argv[0] : "";
  const std::string::size_type slash = self.find_last_of('/');
  return (slash == std::string::npos ? std::string(".") : self.substr(0, slash)) + "/" + name;
}

} // namespace

int main(int argc, char **argv) {
  const std::string sample_path = tool_path(argc, argv, 1, "link_sample");
  const std::string fastread_path = tool_path(argc, argv, 2, "link_fastread");
  assert(::access(sample_path.c_str(), X_OK) == 0);
  assert(::access(fastread_path.c_str(), X_OK) == 0);

  const std::string seg = "/wengine-test-tools-" + std::to_string(::getpid());
  link::ShmPublisher pub(seg, "projectile");
  assert(pub.ok());
  world::Snapshot snap;
  snap.step_index = 7;
  snap.sim_time = 0.07;
  snap.pos_x = {1.5};
  snap.pos_y = {2.5};
  snap.vel_x = {3.0};
  snap.vel_y = {4.0};
  pub.on_snapshot(snap);
  assert(pub.ok() && pub.stats().published == 1);

  const RunResult sample = run_tool(sample_path, {seg, "--frames", "1", "--timeout-ms", "5000"});
  assert(!sample.timed_out && sample.exit_code == 0);
  assert(contains(sample.out, "seq=1 step=7 t=0.07s items=1 channels=6 missed=0"));
  assert(contains(sample.out, "p0.x=1.5"));
  assert(contains(sample.out, "p0.speed=5"));
  assert(contains(sample.out, "p0=(1.5,2.5,0)"));

  const RunResult fastread =
      run_tool(fastread_path, {seg, "--frames", "1", "--timeout-ms", "5000", "--status-every", "0"});
  assert(!fastread.timed_out && fastread.exit_code == 0);
  assert(contains(fastread.out, "done received=1 missed=0 max_gap=0 last_seq=1"));

  const std::array<std::string, 2> tool_paths{sample_path, fastread_path};
  for (const std::string &path : tool_paths) {
    const RunResult bad = run_tool(path, {seg, "--bogus"});
    assert(!bad.timed_out && bad.exit_code == 2);
    assert(contains(bad.err, "unexpected argument '--bogus'"));
    assert(contains(bad.err, "Usage:"));
  }

  const std::string missing = seg + "-missing";
  for (const std::string &path : tool_paths) {
    const RunResult gone = run_tool(path, {missing, "--frames", "1", "--timeout-ms", "300"});
    assert(!gone.timed_out && gone.exit_code == 1);
    assert(contains(gone.err, "timed out waiting for segment"));
    assert(gone.out.empty());
  }

  std::cout << "test_link_tools: OK\n";
  return 0;
}
