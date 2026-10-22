#include "tarang/task_queue.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <future>
#include <vector>

using namespace tarang;

TEST(TaskQueue, RunsJobsInOrder) {
  TaskQueue queue;
  std::vector<int> order;
  std::promise<void> done;
  for (int i = 0; i < 5; ++i) queue.post("job", [&order, i] { order.push_back(i); });
  queue.post("done", [&] { done.set_value(); });
  done.get_future().wait();
  EXPECT_EQ(order, (std::vector<int>{0, 1, 2, 3, 4}));
}

TEST(TaskQueue, ReportsErrorsAndKeepsRunning) {
  std::promise<std::string> error;
  TaskQueue queue([&](const std::string& job, const std::string& what) { error.set_value(job + ": " + what); });
  queue.post("explode", [] { throw std::runtime_error("boom"); });
  EXPECT_EQ(error.get_future().get(), "explode: boom");
  std::promise<void> after;
  queue.post("after", [&] { after.set_value(); });
  EXPECT_EQ(after.get_future().wait_for(std::chrono::seconds(2)), std::future_status::ready);
}

TEST(TaskQueue, ShutdownRejectsNewJobs) {
  TaskQueue queue;
  queue.shutdown();
  EXPECT_FALSE(queue.post("late", [] {}));
  EXPECT_FALSE(queue.busy());
}
