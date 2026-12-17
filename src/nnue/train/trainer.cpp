/**
 * @file trainer.cpp
 * @brief The training loop and the multi-threaded, deterministic CPU step.
 */
#include "nnue/train/trainer.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <numeric>
#include <thread>

#include "nnue/train/backprop.hpp"
#include "nnue/train/random.hpp"

namespace chess::nnue::train {

// A tiny fork-join pool: run(n, task) calls task(0..n-1) on the workers and
// the calling thread, and returns when all are done. Tasks are handed out
// through an atomic counter, so which thread runs which task varies from run
// to run; the callers make sure that does not change any result.
class CpuTrainer::Pool {
public:
    explicit Pool(int threads) {
        for (int i = 1; i < threads; ++i) workers_.emplace_back([this] { worker(); });
    }
    ~Pool() {
        {
            std::lock_guard lock(mutex_);
            stop_ = true;
        }
        wake_.notify_all();
        // std::jthread joins in its destructor.
    }
    Pool(const Pool&) = delete;
    Pool& operator=(const Pool&) = delete;

    void run(int n, const std::function<void(int)>& task) {
        if (workers_.empty()) {
            for (int i = 0; i < n; ++i) task(i);
            return;
        }
        {
            std::lock_guard lock(mutex_);
            task_ = &task;
            count_ = n;
            next_.store(0);
            busy_ = static_cast<int>(workers_.size());
            ++generation_;
        }
        wake_.notify_all();
        work();
        std::unique_lock lock(mutex_);
        done_.wait(lock, [this] { return busy_ == 0; });
        task_ = nullptr;
    }

private:
    void work() {
        for (int i = next_.fetch_add(1); i < count_; i = next_.fetch_add(1)) (*task_)(i);
    }
    void worker() {
        std::uint64_t seen = 0;
        for (;;) {
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock, [&] { return stop_ || generation_ != seen; });
                if (stop_) return;
                seen = generation_;
            }
            work();
            std::lock_guard lock(mutex_);
            if (--busy_ == 0) done_.notify_one();
        }
    }

    std::mutex mutex_;
    std::condition_variable wake_;
    std::condition_variable done_;
    const std::function<void(int)>* task_ = nullptr;
    int count_ = 0;
    std::atomic<int> next_{0};
    int busy_ = 0;
    std::uint64_t generation_ = 0;
    bool stop_ = false;
    std::vector<std::jthread> workers_;  // last: joined before the members above die
};

CpuTrainer::CpuTrainer(FloatNetwork<float> initial, AdamOptions adam, int threads)
    : net_(std::move(initial)),
      adam_(ParameterCount, adam),
      pool_(std::make_unique<Pool>(std::max(1, threads))),
      shard_grads_(Shards, std::vector<float>(ParameterCount, 0.0f)),
      shard_rows_(Shards),
      grad_(ParameterCount, 0.0f) {
    for (auto& rows : shard_rows_) rows.fill(false);
}

CpuTrainer::~CpuTrainer() = default;

double CpuTrainer::step(std::span<const Sample> batch) {
    const std::size_t n = batch.size();
    constexpr std::size_t W0Size = std::size_t{Inputs} * Hidden;

    // 1. Gradients, one shard per task. Shard s always gets the same slice of
    //    the batch, and computes it alone and in order.
    std::array<double, Shards> sse{};
    pool_->run(Shards, [&](int s) {
        auto& g = shard_grads_[static_cast<std::size_t>(s)];
        auto& rows = shard_rows_[static_cast<std::size_t>(s)];
        // Clear only what the last step wrote: the W0 rows it touched (at most
        // ~64 per sample) and the small dense tensors after W0.
        for (int r = 0; r < Inputs; ++r)
            if (rows[static_cast<std::size_t>(r)])
                std::fill_n(g.begin() + static_cast<std::ptrdiff_t>(r) * Hidden, Hidden, 0.0f);
        std::fill(g.begin() + static_cast<std::ptrdiff_t>(W0Size), g.end(), 0.0f);
        rows.fill(false);
        const std::size_t lo = n * static_cast<std::size_t>(s) / Shards;
        const std::size_t hi = n * static_cast<std::size_t>(s + 1) / Shards;
        sse[static_cast<std::size_t>(s)] =
            accumulate_gradients(net_, batch.subspan(lo, hi - lo), n, std::span<float>(g), rows.data());
    });

    // 2. Sum the shards in shard order and take the Adam step, split by
    //    parameter range. Every element is summed and updated on its own, so
    //    how the range is split (and by which thread) changes nothing.
    adam_.begin_step();
    constexpr int RowsPerChunk = 32;
    constexpr int W0Chunks = Inputs / RowsPerChunk;
    constexpr int Chunks = W0Chunks + 1;  // + the dense tensors after W0
    pool_->run(Chunks, [&](int c) {
        std::size_t lo = 0, hi = 0;
        if (c < W0Chunks) {
            for (int r = c * RowsPerChunk; r < (c + 1) * RowsPerChunk; ++r) {
                float* out = grad_.data() + static_cast<std::ptrdiff_t>(r) * Hidden;
                std::fill_n(out, Hidden, 0.0f);
                for (int s = 0; s < Shards; ++s) {
                    // A row the shard did not write is zero there: skipping it
                    // gives the same sum.
                    if (!shard_rows_[static_cast<std::size_t>(s)][static_cast<std::size_t>(r)]) continue;
                    const float* in = shard_grads_[static_cast<std::size_t>(s)].data() + static_cast<std::ptrdiff_t>(r) * Hidden;
                    for (int i = 0; i < Hidden; ++i) out[i] += in[i];
                }
            }
            lo = static_cast<std::size_t>(c) * RowsPerChunk * Hidden;
            hi = lo + std::size_t{RowsPerChunk} * Hidden;
        } else {
            lo = W0Size;
            hi = ParameterCount;
            for (std::size_t i = lo; i < hi; ++i) {
                float sum = 0.0f;
                for (int s = 0; s < Shards; ++s) sum += shard_grads_[static_cast<std::size_t>(s)][i];
                grad_[i] = sum;
            }
        }
        adam_.update(std::span<float>(net_.params).subspan(lo, hi - lo),
                     std::span<const float>(grad_).subspan(lo, hi - lo), lo);
    });

    // 3. Keep W1 and w2 quantizable.
    clamp_for_quantization(net_);

    double total = 0;
    for (double x : sse) total += x;  // in shard order
    return n == 0 ? 0.0 : total / static_cast<double>(n);
}

std::vector<double> train_epochs(TrainerBackend& backend, std::span<const Record> data, const TrainOptions& options,
                                 const std::function<void(const EpochReport&)>& on_epoch) {
    std::vector<double> history;
    if (data.empty() || options.batch <= 0) return history;
    std::vector<std::uint32_t> order(data.size());
    std::iota(order.begin(), order.end(), 0u);
    // A stream of its own, so shuffling does not depend on how the data or
    // the initial weights were drawn.
    Rng rng(options.seed ^ 0x5348'5546'464C'4521ULL);
    std::vector<Sample> batch;
    const auto batch_size = static_cast<std::size_t>(options.batch);
    for (int epoch = 1; epoch <= options.epochs; ++epoch) {
        const auto start = std::chrono::steady_clock::now();
        rng.shuffle(std::span<std::uint32_t>(order));
        double total = 0;
        for (std::size_t first = 0; first < order.size(); first += batch_size) {
            const std::size_t count = std::min(batch_size, order.size() - first);
            batch.resize(count);
            for (std::size_t i = 0; i < count; ++i) batch[i] = record_sample(data[order[first + i]]);
            total += backend.step(batch) * static_cast<double>(count);
        }
        history.push_back(total / static_cast<double>(order.size()));
        if (on_epoch) {
            const std::chrono::duration<double> took = std::chrono::steady_clock::now() - start;
            on_epoch({epoch, history.back(), took.count(), order.size()});
        }
    }
    return history;
}

}  // namespace chess::nnue::train
