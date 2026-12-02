#include "runtime/function/animation/animation_system.h"

#include "resource/res_type/data/skeleton_mask.h"

#include "runtime/function/animation/animation_loader.h"
#include "runtime/function/animation/skeleton.h"
#include "runtime/function/animation/utilities.h"
#include "runtime/function/global/global_context.h"
#include "runtime/resource/asset_manager/asset_manager.h"

#include <filesystem>

namespace Piccolo
{
    namespace
    {
        constexpr float kAnimationFrameRate = 30.0f;

        bool hasSuffix(const std::string& value, const std::string& suffix)
        {
            return value.size() >= suffix.size() &&
                   value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
        }

        std::string normalizeSkeletonAssetPath(const std::string& file_path)
        {
            const std::filesystem::path path(file_path);
            if (path.is_absolute())
            {
                return path.generic_string();
            }

            const std::string generic_path = path.generic_string();
            if (generic_path.rfind("asset/", 0) == 0)
            {
                return generic_path;
            }
            return (std::filesystem::path("asset") / path).generic_string();
        }
    } // namespace

    std::map<std::string, std::shared_ptr<SkeletonData>>    AnimationManager::m_skeleton_definition_cache;
    std::map<std::string, std::shared_ptr<AnimationAsset>>  AnimationManager::m_animation_asset_cache;
    std::map<std::string, std::shared_ptr<AnimationClip>>   AnimationManager::m_animation_data_cache;
    std::map<std::string, std::shared_ptr<AnimSkelMap>>     AnimationManager::m_animation_skeleton_map_cache;
    std::map<std::string, std::shared_ptr<BoneBlendMask>>   AnimationManager::m_skeleton_mask_cache;
    std::map<std::string, std::shared_ptr<ClipBase>>        AnimationManager::m_motion_asset_cache;

    std::shared_ptr<SkeletonData> AnimationManager::tryLoadSkeleton(std::string file_path)
    {
        std::shared_ptr<SkeletonData> res;
        AnimationLoader               loader;
        auto                          found = m_skeleton_definition_cache.find(file_path);
        if (found == m_skeleton_definition_cache.end())
        {
            res = loader.loadSkeletonData(file_path);
            m_skeleton_definition_cache.emplace(file_path, res);
        }
        else
        {
            res = found->second;
        }
        return res;
    }

    std::shared_ptr<AnimationAsset> AnimationManager::tryLoadAnimationAsset(std::string file_path)
    {
        auto found = m_animation_asset_cache.find(file_path);
        if (found != m_animation_asset_cache.end())
        {
            return found->second;
        }

        AnimationLoader                       loader;
        std::shared_ptr<AnimationAsset>       res = loader.loadAnimationAsset(file_path);
        m_animation_asset_cache.emplace(file_path, res);
        return res;
    }

    std::shared_ptr<AnimationClip> AnimationManager::tryLoadAnimation(std::string file_path)
    {
        auto found = m_animation_data_cache.find(file_path);
        if (found != m_animation_data_cache.end())
        {
            return found->second;
        }

        const std::shared_ptr<AnimationAsset> animation_asset = tryLoadAnimationAsset(file_path);
        std::shared_ptr<AnimationClip>        res;
        if (animation_asset)
        {
            res = std::make_shared<AnimationClip>(animation_asset->clip_data);
        }
        m_animation_data_cache.emplace(file_path, res);
        return res;
    }

    std::shared_ptr<ClipBase> AnimationManager::tryLoadMotionAsset(const std::string& file_path)
    {
        auto found = m_motion_asset_cache.find(file_path);
        if (found != m_motion_asset_cache.end())
        {
            return found->second;
        }

        std::shared_ptr<ClipBase> motion;
        if (hasSuffix(file_path, ".animation_clip.json"))
        {
            const std::shared_ptr<AnimationAsset> animation_asset = tryLoadAnimationAsset(file_path);
            if (animation_asset && animation_asset->clip_data.total_frame > 0)
            {
                auto basic_clip                = std::make_shared<BasicClip>();
                basic_clip->m_name             = std::filesystem::path(file_path).filename().generic_string();
                basic_clip->m_clip_file_path   = file_path;
                basic_clip->m_clip_file_length =
                    static_cast<float>(animation_asset->clip_data.total_frame) / kAnimationFrameRate;
                basic_clip->m_anim_skel_map_path.clear();
                motion = basic_clip;
            }
        }
        else
        {
            Reflection::ReflectionPtr<ClipBase> motion_ptr;
            if (g_runtime_global_context.m_asset_manager->loadAsset(file_path, motion_ptr) && motion_ptr)
            {
                motion = std::shared_ptr<ClipBase>(motion_ptr.getPtr(), [](ClipBase* clip) { delete clip; });
            }
        }

        m_motion_asset_cache.emplace(file_path, motion);
        return motion;
    }

    std::shared_ptr<AnimSkelMap> AnimationManager::tryLoadAnimationSkeletonMap(std::string file_path)
    {
        std::shared_ptr<AnimSkelMap> res;
        AnimationLoader              loader;
        auto                         found = m_animation_skeleton_map_cache.find(file_path);
        if (found == m_animation_skeleton_map_cache.end())
        {
            res = loader.loadAnimSkelMap(file_path);
            m_animation_skeleton_map_cache.emplace(file_path, res);
        }
        else
        {
            res = found->second;
        }
        return res;
    }

    std::shared_ptr<BoneBlendMask> AnimationManager::tryLoadSkeletonMask(std::string file_path)
    {
        std::shared_ptr<BoneBlendMask> res;
        AnimationLoader                loader;
        auto                           found = m_skeleton_mask_cache.find(file_path);
        if (found == m_skeleton_mask_cache.end())
        {
            res = loader.loadSkeletonMask(file_path);
            m_skeleton_mask_cache.emplace(file_path, res);
        }
        else
        {
            res = found->second;
        }
        return res;
    }
    ClipData AnimationManager::getClipData(const BasicClip& basic_clip)
    {
        const std::shared_ptr<AnimationClip> animation_clip = tryLoadAnimation(basic_clip.m_clip_file_path);
        if (!animation_clip)
        {
            return {};
        }

        ClipData clip_data;
        clip_data.m_clip = *animation_clip;

        if (!basic_clip.m_anim_skel_map_path.empty())
        {
            const std::shared_ptr<AnimSkelMap> anim_skel_map =
                tryLoadAnimationSkeletonMap(basic_clip.m_anim_skel_map_path);
            if (anim_skel_map)
            {
                clip_data.m_anim_skel_map = *anim_skel_map;
            }
            return clip_data;
        }

        const std::shared_ptr<AnimationAsset> animation_asset =
            tryLoadAnimationAsset(basic_clip.m_clip_file_path);
        if (!animation_asset)
        {
            return clip_data;
        }

        const std::shared_ptr<SkeletonData> skeleton =
            tryLoadSkeleton(normalizeSkeletonAssetPath(animation_asset->skeleton_file_path));
        if (!skeleton)
        {
            return clip_data;
        }

        for (const std::string& node_name : animation_asset->node_map.convert)
        {
            clip_data.m_anim_skel_map.convert.push_back(find_index_by_name(*skeleton, node_name));
        }
        return clip_data;
    }

    BlendStateWithClipData AnimationManager::getBlendStateWithClipData(const BlendState& blend_state)
    {

        for (auto animation_file_path : blend_state.m_blend_clip_file_path)
        {
            tryLoadAnimation(animation_file_path);
        }
        for (auto anim_skel_map_path : blend_state.m_blend_anim_skel_map_path)
        {
            tryLoadAnimationSkeletonMap(anim_skel_map_path);
        }
        for (auto skeleton_mask_path : blend_state.m_blend_mask_file_path)
        {
            tryLoadSkeletonMask(skeleton_mask_path);
        }

        BlendStateWithClipData blend_state_with_clip_data;
        blend_state_with_clip_data.m_clip_count  = blend_state.m_clip_count;
        blend_state_with_clip_data.m_blend_ratio = blend_state.m_blend_ratio;
        for (const auto& iter : blend_state.m_blend_clip_file_path)
        {
            blend_state_with_clip_data.m_blend_clip.push_back(*m_animation_data_cache[iter]);
        }
        for (const auto& iter : blend_state.m_blend_anim_skel_map_path)
        {
            blend_state_with_clip_data.m_blend_anim_skel_map.push_back(*m_animation_skeleton_map_cache[iter]);
        }
        std::vector<std::shared_ptr<BoneBlendMask>> blend_masks;
        for (auto& iter : blend_state.m_blend_mask_file_path)
        {
            blend_masks.push_back(m_skeleton_mask_cache[iter]);
            tryLoadAnimationSkeletonMap(m_skeleton_mask_cache[iter]->skeleton_file_path);
        }
        size_t skeleton_bone_count = m_skeleton_definition_cache[blend_masks[0]->skeleton_file_path]->bones_map.size();
        blend_state_with_clip_data.m_blend_weight.resize(blend_state.m_clip_count);
        for (size_t clip_index = 0; clip_index < blend_state.m_clip_count; clip_index++)
        {
            blend_state_with_clip_data.m_blend_weight[clip_index].m_blend_weight.resize(skeleton_bone_count);
        }
        for (size_t bone_index = 0; bone_index < skeleton_bone_count; bone_index++)
        {
            float sum_weight = 0;
            for (size_t clip_index = 0; clip_index < blend_state.m_clip_count; clip_index++)
            {
                if (blend_masks[clip_index]->enabled[bone_index])
                {
                    sum_weight += blend_state.m_blend_weight[clip_index];
                }
            }
            if (fabs(sum_weight) < 0.0001f)
            {
                // LOG_ERROR
            }
            for (size_t clip_index = 0; clip_index < blend_state.m_clip_count; clip_index++)
            {
                if (blend_masks[clip_index]->enabled[bone_index])
                {

                    blend_state_with_clip_data.m_blend_weight[clip_index].m_blend_weight[bone_index] =
                        blend_state.m_blend_weight[clip_index] / sum_weight;
                }
                else
                {
                    blend_state_with_clip_data.m_blend_weight[clip_index].m_blend_weight[bone_index] = 0;
                }
            }
        }
        return blend_state_with_clip_data;
    }
} // namespace Piccolo
