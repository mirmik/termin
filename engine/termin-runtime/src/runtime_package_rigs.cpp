#include "runtime_package_rigs.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string_view>

namespace termin::runtime::detail {
    namespace {

        // rigs.py writes little-endian fields without padding. A blob entry can
        // start at any byte offset, so do not cast its storage to native structs.
        class RigReader {
            std::span<const uint8_t> remaining;

            const uint8_t* take(size_t size) {
                if (size > remaining.size())
                    throw std::runtime_error("truncated rig payload");
                const auto* data = remaining.data();
                remaining = remaining.subspan(size);
                return data;
            }

        public:
            explicit RigReader(std::span<const uint8_t> bytes) : remaining(bytes) {}

            template <typename T> T read() {
                T value;
                std::memcpy(&value, take(sizeof(T)), sizeof(T));
                if constexpr (std::endian::native == std::endian::big) {
                    auto* bytes = reinterpret_cast<uint8_t*>(&value);
                    std::reverse(bytes, bytes + sizeof(T));
                }
                return value;
            }

            size_t header(std::string_view magic, size_t minimum_record_size) {
                if (std::memcmp(take(magic.size()), magic.data(), magic.size()) != 0)
                    throw std::runtime_error("invalid rig payload type or version");
                const size_t count = read<uint32_t>();
                if (!count || count > remaining.size() / minimum_record_size)
                    throw std::runtime_error("invalid rig record count");
                return count;
            }

            std::string name() {
                const auto length = read<uint32_t>();
                std::string value(reinterpret_cast<const char*>(take(length)), length);
                if (value.find('\0') != std::string::npos)
                    throw std::runtime_error("invalid bone name");
                return value;
            }

            std::vector<double> numbers(size_t count) {
                if (!count || count > remaining.size() / sizeof(double))
                    throw std::runtime_error("empty or truncated track data");
                std::vector<double> values(count);
                if constexpr (std::endian::native == std::endian::little) {
                    std::memcpy(values.data(), take(count * sizeof(double)), count * sizeof(double));
                } else {
                    for (auto& value : values)
                        value = read<double>();
                }
                return values;
            }

            void finish() const {
                if (!remaining.empty())
                    throw std::runtime_error("trailing bytes in rig payload");
            }
        };

        struct ClipDraft {
            std::vector<tc_animation_track_desc> tracks;
            std::vector<std::vector<double>> times, values;

            explicit ClipDraft(size_t count) : tracks(count), times(count), values(count) {}
        };

        PackageRigPublication prepare_clip(RigReader& reader, const std::string& uuid, const std::string& name,
                                           std::stop_token stop) {
            const size_t count = reader.header("TRA1", 18);
            auto draft = std::make_shared<ClipDraft>(count);
            for (size_t i = 0; i < count; ++i) {
                if (stop.stop_requested())
                    return {};
                auto& track = draft->tracks[i];
                track.target_node_index = reader.read<int32_t>();
                const auto path = reader.read<uint8_t>();
                const auto interpolation = reader.read<uint8_t>();
                if (path > TC_ANIMATION_PATH_WEIGHTS || interpolation > TC_ANIMATION_INTERPOLATION_CUBIC_SPLINE)
                    throw std::runtime_error("unknown track path or interpolation");
                track.path = static_cast<tc_animation_path>(path);
                track.interpolation = static_cast<tc_animation_interpolation>(interpolation);
                track.components = reader.read<uint32_t>();
                track.key_count = reader.read<uint32_t>();
                track.value_count = reader.read<uint32_t>();
                draft->times[i] = reader.numbers(track.key_count);
                draft->values[i] = reader.numbers(track.value_count);
                track.times = draft->times[i].data();
                track.values = draft->values[i].data();
            }
            reader.finish();
            // The GLB importer uses seconds and enables looping for every clip.
            return [draft, uuid, name]() -> PackageRig {
                animation::TcAnimationClip clip(tc_animation_publish_tracks(
                    uuid.c_str(), name.c_str(), 1.0, true, draft->tracks.data(), draft->tracks.size()));
                if (!clip.is_valid())
                    throw std::runtime_error("failed to publish animation tracks for " + uuid);
                return clip;
            };
        }

        struct SkeletonDraft {
            std::vector<tc_skeleton_bone_desc> bones;
            std::vector<std::string> names;

            explicit SkeletonDraft(size_t count) : bones(count), names(count) {}
        };

        PackageRigPublication prepare_skeleton(RigReader& reader, const std::string& uuid, const std::string& name,
                                               std::stop_token stop) {
            const size_t count = reader.header("TRS1", 8 + 26 * sizeof(double));
            auto draft = std::make_shared<SkeletonDraft>(count);
            for (size_t i = 0; i < count; ++i) {
                if (stop.stop_requested())
                    return {};
                auto& bone = draft->bones[i];
                bone.parent_index = reader.read<int32_t>();
                draft->names[i] = reader.name();
                bone.name = draft->names[i].c_str();
                for (auto& value : bone.inverse_bind_matrix.m)
                    value = reader.read<double>();
                bone.bind_translation = {reader.read<double>(), reader.read<double>(), reader.read<double>()};
                bone.bind_rotation = {
                    reader.read<double>(), reader.read<double>(), reader.read<double>(), reader.read<double>()};
                bone.bind_scale = {reader.read<double>(), reader.read<double>(), reader.read<double>()};
            }
            reader.finish();
            return [draft, uuid, name]() -> PackageRig {
                auto skeleton = TcSkeleton::from_reference(uuid.c_str(), name.c_str());
                if (!skeleton.replace_bones(draft->bones.data(), draft->bones.size()))
                    throw std::runtime_error("failed to publish skeleton bones for " + uuid);
                return skeleton;
            };
        }

    } // namespace

    PackageRigPublication prepare_package_rig(const std::string& type, const std::string& uuid, const std::string& name,
                                              std::span<const uint8_t> bytes, std::stop_token stop) {
        if (uuid.empty() || uuid.size() >= TC_UUID_SIZE || uuid.find('\0') != std::string::npos ||
            name.empty() || name.find('\0') != std::string::npos)
            throw std::runtime_error("invalid rig resource UUID or name");
        RigReader reader(bytes);
        if (type == "animation_clip")
            return prepare_clip(reader, uuid, name, stop);
        if (type == "skeleton")
            return prepare_skeleton(reader, uuid, name, stop);
        throw std::runtime_error("unknown rig resource type: " + type);
    }

    void RigResources::load(const std::string& type, const std::string& uuid, const std::string& name,
                            std::span<const uint8_t> bytes) {
        handles.push_back(prepare_package_rig(type, uuid, name, bytes)());
    }

} // namespace termin::runtime::detail
