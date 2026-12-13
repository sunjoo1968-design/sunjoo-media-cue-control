// Copyright (C) 2026 SunjooAn. SPDX-License-Identifier: GPL-2.0-or-later.
#pragma once
#include <obs.h>
#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace cue_editor { struct Picture; }
namespace cue_range {
struct DestroyFrame {void operator()(obs_source_frame *frame) const {obs_source_frame_destroy(frame);}};
struct Video {
 uint64_t offset;
 std::unique_ptr<obs_source_frame,DestroyFrame> frame;
};
struct Cache {
 int64_t endMs=0;
 std::vector<Video> video;
 std::vector<float> audio[2];
 uint32_t rate=0,channels=0;
};
// Long cues retain the head and at most two rolling windows within the shared budget.
constexpr int64_t windowMs=250;
struct Reader;
std::shared_ptr<Reader> makeReader();
size_t reservedBytes();
std::shared_ptr<Cache> prepare(const std::string &path,int64_t in,int64_t out,std::atomic<bool> &cancel,cue_editor::Picture *poster,Reader *sequence=nullptr);
}
namespace cue_range { std::shared_ptr<obs_source_frame> firstPicture(const std::string &,std::atomic<bool> &); }
