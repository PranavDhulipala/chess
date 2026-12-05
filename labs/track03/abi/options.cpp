// ABI lab: the library, built as version 2 (ABI_V2 is defined for this file only).
#include "options.hpp"

int library_reads_multipv(const EngineOptions& options) { return options.multipv; }

struct StableOptions::Impl {
    int depth = 10;
    int threads = 1;  // version 2 added this here too: invisible to users
    int multipv = 1;
};

StableOptions::StableOptions() : impl_(new Impl) {}
StableOptions::~StableOptions() { delete impl_; }
void StableOptions::set_multipv(int n) { impl_->multipv = n; }
int StableOptions::multipv() const { return impl_->multipv; }
