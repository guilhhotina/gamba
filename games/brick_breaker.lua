local keys = {}

local paddle = {
    w = 72,
    h = 10,
    x = (WIDTH - 72) * 0.5,
    y = HEIGHT - 26,
    speed = 6,
}

local ball = {
    size = 8,
    x = 0,
    y = 0,
    vx = 0,
    vy = 0,
    speed = 4,
    stuck = true,
}

local bricks = {}
local brick_rows = 6
local brick_cols = 10
local brick_w = 56
local brick_h = 18
local brick_gap = 4
local brick_start_x = 22
local brick_start_y = 36
local lives = 3
local launch_dir = 1
local launch_pressed = false

local function clamp(value, minimum, maximum)
    return math.max(minimum, math.min(maximum, value))
end

local function overlap(a, b)
    return a.x < b.x + b.w
        and a.x + a.w > b.x
        and a.y < b.y + b.h
        and a.y + a.h > b.y
end

local function reset_ball()
    ball.x = paddle.x + (paddle.w - ball.size) * 0.5
    ball.y = paddle.y - ball.size - 2
    ball.vx = ball.speed * launch_dir
    ball.vy = -ball.speed
    ball.stuck = true
end

local function rebuild_bricks()
    bricks = {}
    for row = 0, brick_rows - 1 do
        for col = 0, brick_cols - 1 do
            bricks[#bricks + 1] = {
                x = brick_start_x + col * (brick_w + brick_gap),
                y = brick_start_y + row * (brick_h + brick_gap),
                w = brick_w,
                h = brick_h,
                alive = true,
            }
        end
    end
end

local function restart_round(reset_wall)
    if reset_wall then
        rebuild_bricks()
        lives = 3
    end

    paddle.x = (WIDTH - paddle.w) * 0.5
    launch_dir = -launch_dir
    reset_ball()
end

local function remaining_bricks()
    local total = 0
    for _, brick in ipairs(bricks) do
        if brick.alive then
            total = total + 1
        end
    end
    return total
end

function key(name, pressed)
    keys[name] = pressed
end

rebuild_bricks()
reset_ball()

function tick()
    local move = 0

    if keys.left or keys.a then
        move = move - paddle.speed
    end
    if keys.right or keys.d then
        move = move + paddle.speed
    end

    paddle.x = clamp(paddle.x + move, 8, WIDTH - paddle.w - 8)

    if ball.stuck then
        ball.x = paddle.x + (paddle.w - ball.size) * 0.5
        ball.y = paddle.y - ball.size - 2

        local wants_launch = keys.space or keys.enter or keys.up
        if wants_launch and not launch_pressed then
            ball.stuck = false
        end
        launch_pressed = wants_launch
    else
        local previous_x = ball.x
        local previous_y = ball.y
        local hit = false

        ball.x = ball.x + ball.vx
        ball.y = ball.y + ball.vy

        if ball.x <= 0 then
            ball.x = 0
            ball.vx = math.abs(ball.vx)
        end
        if ball.x + ball.size >= WIDTH then
            ball.x = WIDTH - ball.size
            ball.vx = -math.abs(ball.vx)
        end
        if ball.y <= 0 then
            ball.y = 0
            ball.vy = math.abs(ball.vy)
        end

        if ball.y > HEIGHT then
            lives = lives - 1
            if lives <= 0 then
                restart_round(true)
            else
                restart_round(false)
            end
        end

        local paddle_box = { x = paddle.x, y = paddle.y, w = paddle.w, h = paddle.h }
        local ball_box = { x = ball.x, y = ball.y, w = ball.size, h = ball.size }
        if not ball.stuck and ball.vy > 0 and overlap(ball_box, paddle_box) then
            -- esse offset horizontal dá controle na rebatida sem inventar física demais
            local paddle_center = paddle.x + paddle.w * 0.5
            local ball_center = ball.x + ball.size * 0.5
            local offset = (ball_center - paddle_center) / (paddle.w * 0.5)
            ball.y = paddle.y - ball.size
            ball.vx = offset * 5
            ball.vy = -math.max(3.5, math.abs(ball.speed) + math.abs(offset))
        end

        if not ball.stuck then
            for _, brick in ipairs(bricks) do
                if brick.alive then
                    ball_box.x = ball.x
                    ball_box.y = ball.y
                    if overlap(ball_box, brick) then
                        local previous_box = { x = previous_x, y = previous_y, w = ball.size, h = ball.size }
                        local crossed_x = previous_box.x + previous_box.w <= brick.x or previous_box.x >= brick.x + brick.w
                        local crossed_y = previous_box.y + previous_box.h <= brick.y or previous_box.y >= brick.y + brick.h

                        brick.alive = false
                        hit = true
                        
                        if crossed_x and not crossed_y then
                            ball.vx = -ball.vx
                        elseif crossed_y and not crossed_x then
                            ball.vy = -ball.vy
                        else
                            ball.vy = -ball.vy
                        end
                        break
                    end
                end
            end
        end

        if hit and remaining_bricks() == 0 then
            restart_round(true)
        end
    end

    rect(4, 4, WIDTH - 8, 2)
    rect(4, 4, 2, HEIGHT - 8)
    rect(WIDTH - 6, 4, 2, HEIGHT - 8)

    for _, brick in ipairs(bricks) do
        if brick.alive then
            rect(brick.x, brick.y, brick.w, brick.h)
        end
    end

    for life = 1, lives do
        rect(12 + (life - 1) * 14, HEIGHT - 14, 10, 6)
    end

    rect(paddle.x, paddle.y, paddle.w, paddle.h)
    rect(ball.x, ball.y, ball.size, ball.size)
end
