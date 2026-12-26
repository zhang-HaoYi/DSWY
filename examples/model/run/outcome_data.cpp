// examples/model/run/outcome_data.cpp
// 黑盒层数据搬运实现（对接口见 outcome_data.h）。

#include "run/outcome_data.h"

#include <cstdint>
#include <string>
#include <utility>

namespace app {

void outcome_push_box(V3FrameOutcome& out, const std::array<double, 4>& box,
                      std::string label, std::int64_t class_id,
                      const V3KeypointData& kp) {
    out.boxes.push_back(box);
    out.labels.push_back(std::move(label));
    out.class_ids.push_back(class_id);
    out.keypoints.push_back(kp);
}

V3KeypointData keypoint_from_pose_record(
    const AI::neural_network::v3::run::processors::Record& r) {
    V3KeypointData kp;
    if (!r.is_target) return kp;
    if (!r.kp.has_value() || !r.kp_slot.has_value()) return kp;
    kp.valid = true;
    kp.slot = *r.kp_slot;
    kp.x = (*r.kp)[0];
    kp.y = (*r.kp)[1];
    kp.vis = r.kp_conf.value_or(0.0);
    return kp;
}

void outcome_push_pose_record(V3FrameOutcome& out,
                              const AI::neural_network::v3::run::processors::Record& r,
                              std::string label) {
    outcome_push_box(out, r.bbox, std::move(label), r.class_id,
                     keypoint_from_pose_record(r));
}

}  // namespace app
