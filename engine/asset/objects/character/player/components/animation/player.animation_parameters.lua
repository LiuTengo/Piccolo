function update(delta_time)
    local current_speed = is_moving() and get_motion_speed() or 0.0

    return {
        speed = current_speed,
        jumping = is_jumping()
    }
end
