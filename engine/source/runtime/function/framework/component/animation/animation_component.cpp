#include "runtime/function/framework/component/animation/animation_component.h"

#include "runtime/function/animation/animation_system.h"
#include "runtime/function/framework/object/object.h"
#include "runtime/function/framework/component/motor/motor_component.h"
#include <runtime/engine.h>

#include "runtime/core/base/macro.h"
#include "runtime/function/global/global_context.h"
#include "runtime/resource/asset_manager/asset_manager.h"

#include <cmath>
#include <fstream>
#include <limits>
#include <sstream>

namespace Piccolo
{
    namespace
    {
        std::string jsonToString(const json11::Json& value)
        {
            std::string result;
            value.dump(result);
            return result;
        }

        const char* compareOperatorToString(CompareOperator op)
        {
            switch (op)
            {
                case CompareOperator::Equal:
                    return "Equal";
                case CompareOperator::NotEqual:
                    return "NotEqual";
                case CompareOperator::Greater:
                    return "Greater";
                case CompareOperator::Less:
                    return "Less";
                case CompareOperator::GreaterEqual:
                    return "GreaterEqual";
                case CompareOperator::LessEqual:
                    return "LessEqual";
            }
            return "Unknown";
        }

        const char* luaTypeToString(sol::type type)
        {
            switch (type)
            {
                case sol::type::none:
                    return "none";
                case sol::type::lua_nil:
                    return "nil";
                case sol::type::string:
                    return "string";
                case sol::type::number:
                    return "number";
                case sol::type::thread:
                    return "thread";
                case sol::type::boolean:
                    return "boolean";
                case sol::type::function:
                    return "function";
                case sol::type::userdata:
                    return "userdata";
                case sol::type::lightuserdata:
                    return "lightuserdata";
                case sol::type::table:
                    return "table";
                case sol::type::poly:
                    return "poly";
                default:
                    return "unknown";
            }
        }

        std::string luaObjectToString(const sol::object& value)
        {
            switch (value.get_type())
            {
                case sol::type::string:
                    return value.as<std::string>();
                case sol::type::number:
                    return std::to_string(value.as<double>());
                case sol::type::boolean:
                    return value.as<bool>() ? "true" : "false";
                case sol::type::lua_nil:
                    return "nil";
                default:
                    return std::string("<") + luaTypeToString(value.get_type()) + ">";
            }
        }
    } // namespace

    void AnimationComponent::postLoadResource(std::weak_ptr<GObject> parent_object)
    {
        m_parent_object = parent_object;

        auto skeleton_res = AnimationManager::tryLoadSkeleton(m_animation_res.m_skeleton_file_path);
        m_skeleton.buildSkeleton(*skeleton_res);

        // 使用 AssetManager 将资源相对路径解析为引擎配置的完整路径。
        if (loadAnimationFSM())
        {
            if (!AnimationFSM::DeserializeFSM(m_animation_fsm_json, m_animation_fsm))
            {
                LOG_ERROR("Animation FSM could not be initialized.");
            }
            initializeFSMParameters();
        }

        // 启动 Lua 环境
        m_lua_state.open_libraries(sol::lib::base, sol::lib::math);
        m_lua_state["GameObject"] = m_parent_object;
        bindLuaMotionApi();
        loadLuaParameterScript();
    }

    bool AnimationComponent::loadAnimationFSM()
    {
        m_animation_fsm_json = json11::Json();

        if (m_animation_res.m_fsm_file_path.empty())
        {
            LOG_ERROR("Animation FSM file path is empty.");
            return false;
        }

        const std::filesystem::path fsm_file_path =
            g_runtime_global_context.m_asset_manager->getFullPath(m_animation_res.m_fsm_file_path);

        std::ifstream fsm_file(fsm_file_path);
        if (!fsm_file.is_open())
        {
            LOG_ERROR("Open animation FSM file failed: {}", fsm_file_path.generic_string());
            return false;
        }

        std::stringstream buffer;
        buffer << fsm_file.rdbuf();

        std::string   parse_error;
        json11::Json parsed_json = json11::Json::parse(buffer.str(), parse_error);
        if (!parse_error.empty())
        {
            LOG_ERROR("Parse animation FSM file failed: {} ({})", fsm_file_path.generic_string(), parse_error);
            return false;
        }

        if (!parsed_json.is_object())
        {
            LOG_ERROR("Animation FSM root must be a JSON object: {}", fsm_file_path.generic_string());
            return false;
        }

        m_animation_fsm_json = parsed_json;
        LOG_INFO("Animation FSM loaded: {}, states={}",
                 fsm_file_path.generic_string(),
                 m_animation_fsm_json["states"].array_items().size());
        return true;
    }

    void AnimationComponent::initializeFSMParameters()
    {
        for (const json11::Json& parameter : m_animation_fsm_json["parameters"].array_items())
        {
            const std::string   parameter_name = parameter["name"].string_value();
            const std::string   parameter_type = parameter["type"].string_value();
            const json11::Json& default_value  = parameter["default_value"];

            if (!parameter_name.empty() && !default_value.is_null())
            {
                m_signal[parameter_name] = default_value;
            }
            else if (!parameter_name.empty() && parameter_type == "Bool")
            {
                m_signal[parameter_name] = false;
            }
            else if (!parameter_name.empty())
            {
                m_signal[parameter_name] = 0.0;
            }
        }
    }

    bool AnimationComponent::loadLuaParameterScript()
    {
        if (m_lua_script.empty())
        {
            LOG_ERROR("Animation Lua script path is empty.");
            return false;
        }

        LOG_INFO("Animation Lua script configured path: {}", m_lua_script);

        const std::filesystem::path script_path =
            g_runtime_global_context.m_asset_manager->getFullPath(m_lua_script);
        LOG_INFO("Animation Lua script full path: {}", script_path.generic_string());
        std::ifstream script_file(script_path);
        if (!script_file.is_open())
        {
            LOG_ERROR("Open animation Lua script failed: {}", script_path.generic_string());
            return false;
        }

        std::stringstream buffer;
        buffer << script_file.rdbuf();

        sol::protected_function_result script_result = m_lua_state.script(buffer.str());
        if (!script_result.valid())
        {
            sol::error error = script_result;
            LOG_ERROR("Load animation Lua script failed: {}", error.what());
            return false;
        }

        sol::object update_function = m_lua_state["update"];
        if (update_function.get_type() != sol::type::function)
        {
            LOG_ERROR("Animation Lua script must define a global update function, actual type: {}",
                      luaTypeToString(update_function.get_type()));
            return false;
        }

        m_lua_update_func = update_function.as<sol::protected_function>();
        LOG_INFO("Animation Lua loaded: {}", script_path.generic_string());
        return true;
    }

    void AnimationComponent::bindLuaMotionApi()
    {
        m_lua_state.set_function("get_motion_speed", [this]() {
            const MotorComponent* motor = getMotorComponent();
            return motor != nullptr ? motor->getSpeed() : 0.0f;
        });
        m_lua_state.set_function("get_motion_speed_ratio", [this]() {
            const MotorComponent* motor = getMotorComponent();
            return motor != nullptr ? motor->getSpeedRatio() : 0.0f;
        });
        m_lua_state.set_function("get_motion_vertical_speed", [this]() {
            const MotorComponent* motor = getMotorComponent();
            return motor != nullptr ? motor->getVerticalSpeed() : 0.0f;
        });
        m_lua_state.set_function("is_moving", [this]() {
            const MotorComponent* motor = getMotorComponent();
            return motor != nullptr && motor->getIsMoving();
        });
        m_lua_state.set_function("is_jumping", [this]() {
            const MotorComponent* motor = getMotorComponent();
            return motor != nullptr && motor->getIsJumping();
        });
        m_lua_state.set_function("get_move_direction_x", [this]() {
            const MotorComponent* motor = getMotorComponent();
            return motor != nullptr ? motor->getMoveDirection().x : 0.0f;
        });
        m_lua_state.set_function("get_move_direction_y", [this]() {
            const MotorComponent* motor = getMotorComponent();
            return motor != nullptr ? motor->getMoveDirection().y : 0.0f;
        });
    }

    MotorComponent* AnimationComponent::getMotorComponent() const
    {
        std::shared_ptr<GObject> parent_object = m_parent_object.lock();
        if (parent_object == nullptr)
            return nullptr;
        return parent_object->tryGetComponent<MotorComponent>("MotorComponent");
    }

    const json11::Json* AnimationComponent::findAnimationParameterDefinition(
        const std::string& parameter_name) const
    {
        for (const json11::Json& parameter : m_animation_fsm_json["parameters"].array_items())
        {
            if (parameter["name"].string_value() == parameter_name)
                return &parameter;
        }
        return nullptr;
    }

    bool AnimationComponent::applyLuaParameterTable(const sol::table& values, bool log_values)
    {
        json11::Json::object validated_values;
        bool                  all_values_valid = true;

        for (const auto& entry : values)
        {
            const sol::object key   = entry.first;
            const sol::object value = entry.second;

            if (log_values)
            {
                LOG_INFO("Animation Lua table entry: key_type={}, key={}, value_type={}, value={}",
                         luaTypeToString(key.get_type()),
                         luaObjectToString(key),
                         luaTypeToString(value.get_type()),
                         luaObjectToString(value));
            }

            if (key.get_type() != sol::type::string)
            {
                LOG_ERROR("Animation Lua parameter keys must be strings.");
                all_values_valid = false;
                continue;
            }

            const std::string   parameter_name = key.as<std::string>();
            const json11::Json* parameter      = findAnimationParameterDefinition(parameter_name);
            if (parameter == nullptr)
            {
                LOG_ERROR("Unknown animation parameter returned by Lua: {}", parameter_name);
                all_values_valid = false;
                continue;
            }

            const std::string parameter_type = (*parameter)["type"].string_value();
            if (parameter_type == "Bool")
            {
                if (value.get_type() != sol::type::boolean)
                {
                    LOG_ERROR("Animation Lua parameter '{}' must be a bool.", parameter_name);
                    all_values_valid = false;
                    continue;
                }
                validated_values[parameter_name] = value.as<bool>();
            }
            else if (parameter_type == "Float" || parameter_type == "Int")
            {
                if (value.get_type() != sol::type::number)
                {
                    LOG_ERROR("Animation Lua parameter '{}' must be a number.", parameter_name);
                    all_values_valid = false;
                    continue;
                }

                const double number = value.as<double>();
                if (!std::isfinite(number))
                {
                    LOG_ERROR("Animation Lua parameter '{}' must be finite.", parameter_name);
                    all_values_valid = false;
                    continue;
                }

                if (parameter_type == "Int" &&
                    (number != std::trunc(number) ||
                     number < static_cast<double>(std::numeric_limits<int>::min()) ||
                     number > static_cast<double>(std::numeric_limits<int>::max())))
                {
                    LOG_ERROR("Animation Lua parameter '{}' must be an integer.", parameter_name);
                    all_values_valid = false;
                    continue;
                }
                validated_values[parameter_name] = number;
            }
            else
            {
                LOG_ERROR("Animation parameter '{}' has unsupported type '{}'.",
                          parameter_name,
                          parameter_type);
                all_values_valid = false;
            }
        }

        for (const auto& value : validated_values)
        {
            m_signal[value.first] = value.second;
            if (log_values)
            {
                LOG_INFO("Animation FSM parameter updated: {} = {}",
                         value.first,
                         jsonToString(value.second));
            }
        }
        return all_values_valid;
    }

    AnimationPose AnimationComponent::blend1D(float desired_ratio, BlendSpace1D* blend_state)
    {
        if (blend_state->m_values.size() < 2)
        {
            // no need to interpolate
            return AnimationPose();
        }
        const auto& key_it    = m_signal.find(blend_state->m_key);
        double      key_value = 0;
        if (key_it != m_signal.end())
        {
            if (key_it->second.is_number())
            {
                key_value = key_it->second.number_value();
            }
        }
        int max_smaller = -1;
        for (auto value : blend_state->m_values)
        {
            if (value <= key_value)
            {
                max_smaller++;
            }
            else
            {
                break;
            }
        }

        for (auto& weight : blend_state->m_blend_weight)
        {
            weight = 0;
        }
        if (max_smaller == -1)
        {
            blend_state->m_blend_weight[0] = 1.0f;
        }
        else if (max_smaller == blend_state->m_values.size() - 1)
        {
            blend_state->m_blend_weight[max_smaller] = 1.0f;
        }
        else
        {
            auto l = blend_state->m_values[max_smaller];
            auto r = blend_state->m_values[max_smaller + 1];

            if (l == r)
            {
                // some error
            }

            float weight = (key_value - l) / (r - l);

            blend_state->m_blend_weight[max_smaller + 1] = weight;
            blend_state->m_blend_weight[max_smaller]     = 1 - weight;
        }
        return blend(desired_ratio, blend_state);
    }


    void AnimationComponent::evaluateStatePose(const std::shared_ptr<ClipBase>& clip,
                                                float                           ratio,
                                                AnimationPose&                  out_pose)
    {
        if (!clip)
        {
            return;
        }

        if (auto* blend_state_1d = dynamic_cast<BlendSpace1D*>(clip.get()))
        {
            out_pose = blend1D(ratio, blend_state_1d);
        }
        else if (auto* blend_state = dynamic_cast<BlendState*>(clip.get()))
        {
            out_pose = blend(ratio, blend_state);
        }
        else if (auto* basic_clip = dynamic_cast<BasicClip*>(clip.get()))
        {
            out_pose = animateBasicClip(ratio, basic_clip);
        }
    }

    std::shared_ptr<ClipBase> AnimationComponent::resolveMotionAsset(const std::string& file_path)
    {
        if (file_path.empty())
        {
            return {};
        }

        const auto found = m_motion_asset_cache.find(file_path);
        if (found != m_motion_asset_cache.end())
        {
            return found->second;
        }

        std::shared_ptr<ClipBase> motion_asset = AnimationManager::tryLoadMotionAsset(file_path);
        if (!motion_asset)
        {
            LOG_ERROR("Animation state motion asset could not be loaded: {}", file_path);
        }
        m_motion_asset_cache.emplace(file_path, motion_asset);
        return motion_asset;
    }

    void AnimationComponent::crossfade(const AnimationPose& src_pose, const AnimationPose& target_pose, float alpha, AnimationPose& out_pose)
    {
        float t = alpha * alpha * (3 - 2 * alpha);
		int bone_count = std::min(src_pose.m_bone_poses.size(), target_pose.m_bone_poses.size());

        out_pose.m_reorder = false;
        out_pose.m_bone_poses.resize(bone_count);

        for (int i = 0; i< bone_count; i++) {
			const Transform& src_transform = src_pose.m_bone_poses[i];
			const Transform& target_transform = target_pose.m_bone_poses[i];

            // 线性插值位置和缩放
            Vector3 blended_position = src_transform.m_position * (1.0f - t) + target_transform.m_position * t;
            Vector3 blended_scale = src_transform.m_scale * (1.0f - t) + target_transform.m_scale * t;
            // 球面线性插值旋转
            Quaternion blended_rotation = Quaternion::sLerp(t,src_transform.m_rotation, target_transform.m_rotation,true);
			out_pose.m_bone_poses[i] = Transform(blended_position, blended_rotation, blended_scale);
        }
    }

    void AnimationComponent::tick(float delta_time)
    {
        if ((m_tick_in_editor_mode == false) && g_is_editor_mode)
            return;
        if (!m_animation_fsm.hasValidState())
            return;

        // Deprecated Tick Logic
        //std::string name = m_animation_fsm.getCurrentClipBaseName();
        //for (auto blend_state : m_animation_res.m_clips)
        //{
        //    if (blend_state->m_name == name)
        //    {
        //        float length        = blend_state->getLength();
        //        float delta_ratio   = delta_time / length;
        //        float desired_ratio = delta_ratio + m_ratio;
        //        if (desired_ratio >= 1.f)
        //        {
        //            desired_ratio = desired_ratio - floor(desired_ratio);
        //            updateSignal("clip_finish", true);
        //        }
        //        else
        //        {
        //            updateSignal("clip_finish", false);
        //        }
        //        bool restart = m_animation_fsm.update(m_signal);
        //        if (!restart)
        //        {
        //            m_ratio = desired_ratio;
        //        }
        //        else
        //        {
        //            m_ratio = 0;
        //        }
        //        break;
        //    }
        //}
        //name = m_animation_fsm.getCurrentClipBaseName();
        //for (auto clip : m_animation_res.m_clips)
        //{
        //    if (clip->m_name == name)
        //    {
        //        if (clip.getTypeName() == "BlendSpace1D")
        //        {
        //            auto blend_state_1d_pre = static_cast<BlendSpace1D*>(clip);
        //            blend1D(m_ratio, blend_state_1d_pre);
        //        }
        //        else if (clip.getTypeName() == "BlendState")
        //        {
        //            auto blend_state = static_cast<BlendState*>(clip);
        //            blend(m_ratio, blend_state);
        //        }
        //        else if (clip.getTypeName() == "BasicClip")
        //        {
        //            auto basic_clip = static_cast<BasicClip*>(clip);
        //            animateBasicClip(m_ratio, basic_clip);
        //        }
        //        break;
        //    }
        //}
    
        // 参数更新 update parameters
		parameter_update(delta_time);

        //region 暂时的方法 更新一下播放进度
        auto cur_clip = resolveMotionAsset(m_animation_fsm.getCurrentClipPath());
		auto cur_node = m_animation_fsm.getCurrentNode();
        if (!cur_clip)
            return;

        // 3. 更新播放进度
        float length = cur_clip->getLength();

        if (length <= 0.0f)
            return;

        float desired_ratio = m_ratio + delta_time / length;

        bool clip_finished = false;
        if (cur_node.loop)
        {
			// 循环时 ratio 超过1.0f时，取余数
            m_ratio = std::fmod(desired_ratio, 1.0f);
            clip_finished = false;
        }
        else
        {
            // 非循环时 ratio 超过1.0f时，动画结束
            clip_finished = desired_ratio >= 1.0f;
            m_ratio = std::min(desired_ratio, 1.0f);
        }

        updateSignal("clip_finish", clip_finished);
		//endregion 更新播放进度

		// 更新动画状态机 update animation state machine
        FSMUpdateRes fsm_res = FSMUpdateRes();
        bool state_change = m_animation_fsm.update_fsm(m_signal, fsm_res);

        // 5. 根据是否切换状态更新播放进度
        m_ratio = (state_change) ? 0.0f : m_ratio;

        
        float alpha = 1.0f;
        if (state_change) {
            m_transition_active = true;
            m_cross_duration = m_animation_fsm.m_transitions.at(fsm_res.transition_id).transition_duration;
            m_elapsed_time = 0.0f;
            m_skeleton.extractPose(src_pose);

        }

        if (m_cross_duration > 0.0001f) {
            alpha = std::clamp(m_elapsed_time / m_cross_duration, 0.0f, 1.0f);
        }
        else {
			alpha = 1.0f;
        }
        m_elapsed_time += delta_time;

        // 拿到当前的Clip 根据ratio获取clip的pose并和当前pose做blend
        AnimationPose target_pose;
        auto target_clip = resolveMotionAsset(m_animation_fsm.getCurrentClipPath());
        if (!target_clip)
        {
            return;
        }
        evaluateStatePose(target_clip, m_ratio, target_pose);


        //Cross fade
        AnimationPose final_pose;
        if (m_transition_active) {
            crossfade(src_pose, target_pose, alpha, final_pose);
            m_skeleton.applyPose(final_pose);
            m_animation_result = m_skeleton.outputAnimationResult();
        }
        else {
            m_skeleton.applyPose(target_pose);
            m_animation_result = m_skeleton.outputAnimationResult();
        }

        if (m_transition_active && m_elapsed_time > m_cross_duration) {
            m_transition_active = false;
        }
    }

    void AnimationComponent::parameter_update(float delta_tick)
    {
        if (!m_lua_update_func.valid())
        {
            if (m_lua_debug_log_frames_remaining > 0)
            {
                LOG_ERROR("Animation Lua update function is not valid.");
                m_lua_debug_log_frames_remaining = 0;
            }
            return;
        }

        m_lua_state["delta_time"] = delta_tick;
        sol::protected_function_result result = m_lua_update_func(delta_tick);
        const bool                      log_values = m_lua_debug_log_frames_remaining > 0;
        if (!result.valid())
        {
            sol::error error = result;
            LOG_ERROR("Animation Lua update failed: {}", error.what());
            if (log_values)
                --m_lua_debug_log_frames_remaining;
            return;
        }

        if (log_values)
        {
            LOG_INFO("Animation Lua result: return_count={}, first_type={}",
                     result.return_count(),
                     luaTypeToString(result.get_type()));
        }

        if (result.return_count() != 1 || result.get_type() != sol::type::table)
        {
            LOG_ERROR("Animation Lua update must return exactly one table.");
            if (log_values)
                --m_lua_debug_log_frames_remaining;
            return;
        }

        applyLuaParameterTable(result.get<sol::table>(), log_values);
        if (log_values)
            --m_lua_debug_log_frames_remaining;
    }

    const AnimationResult& AnimationComponent::getResult() const { return m_animation_result; }

    AnimationDebugInfo AnimationComponent::buildDebugInfo() const
    {
        AnimationDebugInfo info;
        if (!m_animation_fsm.hasValidState())
            return info;

        const FSMNode& current_node = m_animation_fsm.getCurrentNode();
        info.m_valid              = true;
        info.m_state_id           = current_node.state_id;
        info.m_state_name         = current_node.state_name;
        info.m_clip_path          = current_node.clip_path;
        info.m_loop               = current_node.loop;
        info.m_playback_ratio     = m_ratio;
        info.m_transition_active  = m_transition_active;
        info.m_transition_elapsed = m_elapsed_time;
        info.m_transition_duration = m_cross_duration;
        info.m_transition_alpha =
            m_transition_active && m_cross_duration > 0.0001f
                ? std::clamp(m_elapsed_time / m_cross_duration, 0.0f, 1.0f)
                : 1.0f;

        for (const auto& signal : m_signal)
        {
            info.m_signals.emplace_back(signal.first, jsonToString(signal.second));
        }

        for (uint16_t transition_id : current_node.transitions)
        {
            const auto transition_iter = m_animation_fsm.m_transitions.find(transition_id);
            if (transition_iter == m_animation_fsm.m_transitions.end())
                continue;

            const FSMTransition& transition = transition_iter->second;
            AnimationTransitionDebugInfo transition_info;
            transition_info.m_transition_id       = transition_id;
            transition_info.m_source_state_id     = transition.source;
            transition_info.m_target_state_id     = transition.target;
            transition_info.m_transition_duration = transition.transition_duration;
            transition_info.m_matched             = transition.checkCondition(m_signal);
            const auto target_node_iter = m_animation_fsm.m_nodes.find(transition.target);
            transition_info.m_target_state_name =
                target_node_iter != m_animation_fsm.m_nodes.end()
                    ? target_node_iter->second.state_name
                    : "<invalid>";

            for (const FSMCondition& condition : transition.conditions)
            {
                AnimationConditionDebugInfo condition_info;
                condition_info.m_parameter_name = condition.parameter_name;
                condition_info.m_operator_name  = compareOperatorToString(condition.op);
                condition_info.m_expected_value = jsonToString(condition.value);

                const auto found = m_signal.find(condition.parameter_name);
                condition_info.m_parameter_exists = found != m_signal.end();
                if (condition_info.m_parameter_exists)
                {
                    condition_info.m_actual_value = jsonToString(found->second);
                    condition_info.m_matched      = condition.evaluate(found->second);
                }
                else
                {
                    condition_info.m_actual_value = "<missing>";
                }
                transition_info.m_conditions.push_back(condition_info);
            }
            info.m_transitions.push_back(transition_info);
        }

        return info;
    }

    AnimationPose AnimationComponent::animateBasicClip(float desired_ratio, BasicClip* basic_clip)
    {
        auto                       clip_data = AnimationManager::getClipData(*basic_clip);

            AnimationPose pose(clip_data.m_clip,
                               desired_ratio,
                               clip_data.m_anim_skel_map);
            m_skeleton.resetSkeleton();
            m_skeleton.applyAdditivePose(pose);
            m_skeleton.extractPose(pose);
        
			return pose;
        //m_skeleton.applyPose(pose);
        //m_animation_result = m_skeleton.outputAnimationResult();
    }
    AnimationPose AnimationComponent::blend(float desired_ratio, BlendState* blend_state)
    {

        for (auto& ratio : blend_state->m_blend_ratio)
        {
            ratio = desired_ratio;
        }
        auto                       blendStateData = AnimationManager::getBlendStateWithClipData(*blend_state);
        std::vector<AnimationPose> poses;
        for (int i = 0; i < blendStateData.m_clip_count; i++)
        {
            AnimationPose pose(blendStateData.m_blend_clip[i],
                               blendStateData.m_blend_weight[i],
                               blendStateData.m_blend_ratio[i],
                               blendStateData.m_blend_anim_skel_map[i]);
            m_skeleton.resetSkeleton();
            m_skeleton.applyAdditivePose(pose);
            m_skeleton.extractPose(pose);
            poses.push_back(pose);
        }
        for (int i = 1; i < blendStateData.m_clip_count; i++)
        {
            for (auto& pose : poses[i].m_weight.m_blend_weight)
            {
                pose = blend_state->m_blend_weight[i];
            }
            poses[0].blend(poses[i]);
        }

        return poses[0];
        //m_skeleton.applyPose(poses[0]);
        //m_animation_result = m_skeleton.outputAnimationResult();
    }
} // namespace Pilot
