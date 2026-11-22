#include "app/pose_list.hpp"

#include "engine/io/pose_names.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>

namespace fv::app {

namespace {
// The old app's slider ends: a turn's, degrees; a move's, centimetres; a scale's, a factor
constexpr double kTurnReach  = 180.0;
constexpr double kMoveReach  = 200.0;
constexpr double kScaleLeast = 0.0;
constexpr double kScaleMost  = 3.0;
// and the steps they go in, and the places their numbers show
constexpr double kTurnStep    = 0.5;
constexpr double kMoveStep    = 0.1;
constexpr double kScaleStep   = 0.01;
constexpr int    kTurnPlaces  = 1;
constexpr int    kScalePlaces = 2;

QString textOf(std::string_view name) {
  return QString::fromUtf8(name.data(), qsizetype(name.size()));
}

std::string lowered(std::string_view text) {
  std::string out(text);
  std::ranges::transform(out, out.begin(), [](char c) { return char(std::tolower(static_cast<unsigned char>(c))); });
  return out;
}
}  // namespace

std::vector<PoseListGroup> poseList(const daz::PoseRig& rig, const daz::PoseReading& reading, std::string_view filter, bool onlyPosed) {
  const std::string          wanted = lowered(filter);
  std::vector<PoseListGroup> out;
  for(size_t g = 0; g < daz::kPoseGroups; ++g) {
    PoseListGroup group{.group = daz::PoseGroup(g)};
    for(uint32_t b = 0; b < rig.bones.size(); ++b) {
      const daz::PoseBone& bone = rig.bones[b];
      if(bone.group != group.group || bone.axes.empty())
        continue;
      if(!wanted.empty() && lowered(bone.label).find(wanted) == std::string::npos
         && lowered(bone.name).find(wanted) == std::string::npos)
        continue;
      if(onlyPosed && !reading.posed(b))
        continue;
      group.bones.push_back(b);
    }
    if(!group.bones.empty())
      out.push_back(std::move(group));
  }
  return out;
}

bool poseGroupOpenAtFirst(daz::PoseGroup group, bool narrowed) {
  return narrowed || group == daz::PoseGroup::Figure || group == daz::PoseGroup::Torso;
}

PoseAxisRange poseAxisRange(const daz::PoseAxis& axis) {
  // free channels (the figure's own, the hip's moves) have limits of thousands: kept to a usable slider
  switch(axis.motion) {
    case daz::Motion::Rotation:
      return {std::max(double(axis.min), -kTurnReach), std::min(double(axis.max), kTurnReach), kTurnStep, kTurnPlaces};
    case daz::Motion::Translation:
      return {std::max(double(axis.min), -kMoveReach), std::min(double(axis.max), kMoveReach), kMoveStep, kTurnPlaces};
    default:
      return {std::max(double(axis.min), kScaleLeast), std::min(double(axis.max), kScaleMost), kScaleStep, kScalePlaces};
  }
}

QString poseAxisName(const daz::PoseAxis& axis) {
  const QString letter = axis.axis >= 0 && axis.axis < 3 ? QString(QChar('X' + axis.axis)) : QString();
  switch(axis.motion) {
    case daz::Motion::Rotation:
      return axis.label.empty() ? QStringLiteral("%1 Rotate").arg(letter) : QString::fromStdString(axis.label);
    case daz::Motion::Translation:
      return QStringLiteral("Move %1").arg(letter);
    default:
      return axis.axis == daz::kGeneralAxis ? QStringLiteral("Scale") : QStringLiteral("Scale %1").arg(letter);
  }
}

QString poseAxisLabel(const daz::PoseAxis& axis) {
  // a turn's unit goes on its label: the number beside it has no room for it
  return axis.motion == daz::Motion::Rotation ? QStringLiteral("%1 (°)").arg(poseAxisName(axis)) : poseAxisName(axis);
}

QString poseChannelName(const daz::PoseAxis& axis) {
  if(size_t(axis.motion) >= io::kPoseKindNames.size() || axis.axis < 0 || size_t(axis.axis) >= io::kPoseAxisNames.size())
    return {};
  return QStringLiteral("%1 %2").arg(textOf(io::kPoseKindNames[size_t(axis.motion)]),
                                     textOf(io::kPoseAxisNames[size_t(axis.axis)]));
}

QString poseText(const std::vector<daz::PoseValue>& pose) {
  QJsonArray out;
  for(const daz::PoseValue& value : pose) {
    if(value.axis < 0 || size_t(value.axis) >= io::kPoseAxisNames.size())
      continue;
    out.append(QJsonObject{{"bone", QString::fromStdString(value.bone)},
                           {"kind", textOf(io::kPoseKindNames[size_t(value.motion)])},
                           {"axis", textOf(io::kPoseAxisNames[size_t(value.axis)])},
                           {"value", double(value.value)}});
  }
  return QString::fromUtf8(QJsonDocument(out).toJson(QJsonDocument::Compact));
}

std::optional<std::vector<daz::PoseValue>> poseFromText(const QString& text) {
  const QJsonDocument document = QJsonDocument::fromJson(text.toUtf8());
  if(!document.isArray())
    return std::nullopt;
  std::vector<daz::PoseValue> out;
  for(const QJsonValue entry : document.array()) {
    const QJsonObject object = entry.toObject();
    const std::string kind   = object.value("kind").toString().toStdString();
    const std::string axis   = object.value("axis").toString().toStdString();
    const auto        k      = io::poseKindOf(kind);
    const auto        a      = io::poseAxisOf(axis);
    const QString     bone   = object.value("bone").toString();
    if(bone.isEmpty() || !k || !a || !object.value("value").isDouble()
       || (*a == daz::kGeneralAxis && daz::Motion(*k) != daz::Motion::Scale))
      continue;
    out.push_back(
        {.bone = bone.toStdString(), .motion = daz::Motion(*k), .axis = *a, .value = float(object.value("value").toDouble())});
  }
  if(out.empty())
    return std::nullopt;
  return out;
}

}  // namespace fv::app
