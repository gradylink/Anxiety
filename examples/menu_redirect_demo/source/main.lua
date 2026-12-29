import "CoreLibs/object"
import "CoreLibs/graphics"

local gfx = playdate.graphics
local log = {}

local function record(msg)
    table.insert(log, msg)
    if #log > 12 then table.remove(log, 1) end
    print("[menu-test] " .. msg)
end

local menu = playdate.getSystemMenu()

menu:addMenuItem("native action", function() record("native action fired") end)
local nativeCheckedValue = false
menu:addCheckmarkMenuItem("native check", nativeCheckedValue, function(value)
    record("native check -> " .. tostring(value))
end)
menu:addOptionsMenuItem("native list", { "one", "two", "three" }, function(value)
    record("native list -> " .. tostring(value))
end)

menu:addMenuItem("redirect action 1", function() record("redirect action 1 fired") end)
local redirectCheck1 = menu:addCheckmarkMenuItem("redirect check 1", false, function(value)
    record("redirect check 1 -> " .. tostring(value))
end)
local redirectList1 = menu:addOptionsMenuItem("redirect list 1", { "red", "green", "blue" }, function(value)
    record("redirect list 1 -> " .. tostring(value))
end)
menu:addMenuItem("redirect action 2", function() record("redirect action 2 fired") end)
menu:addCheckmarkMenuItem("redirect check 2", true, function(value)
    record("redirect check 2 -> " .. tostring(value))
end)

record("8 menu items added (3 native + 5 redirected)")

local dynamicItems = {}
local dynamicCounter = 0

local function addDynamicItem()
    dynamicCounter += 1
    local title = "dynamic " .. dynamicCounter
    local item = menu:addMenuItem(title, function() record(title .. " fired") end)
    table.insert(dynamicItems, item)
    record("added " .. title)
end

local function removeLastDynamicItem()
    local item = table.remove(dynamicItems)
    if item == nil then
        record("no dynamic item to remove")
        return
    end
    menu:removeMenuItem(item)
    record("removed a dynamic item")
end

local function runItemApiChecks()
    local items = menu:getMenuItems()
    local titles = {}
    for i, item in ipairs(items) do
        titles[i] = item:getTitle()
    end
    record("getMenuItems: " .. #items .. " items: " .. table.concat(titles, ", "))

    local before = redirectCheck1:getValue()
    redirectCheck1:setValue(not before)
    local after = redirectCheck1:getValue()
    record("redirect check 1 getValue/setValue: " .. tostring(before) .. " -> " .. tostring(after))

    local beforeTitle = redirectList1:getTitle()
    redirectList1:setTitle(beforeTitle .. "*")
    record("redirect list 1 setTitle/getTitle -> " .. redirectList1:getTitle())

    redirectList1:setCallback(function(value)
        record("redirect list 1 (new callback) -> " .. tostring(value))
    end)
    record("redirect list 1 setCallback installed")
end

local customMenuImageOn = false
local customMenuImage = nil

local function buildCustomMenuImage()
    local img = gfx.image.new(400, 240)
    gfx.lockFocus(img)
    gfx.setColor(gfx.kColorBlack)
    gfx.fillRect(0, 0, 400, 240)
    gfx.setColor(gfx.kColorWhite)
    for x = 0, 400, 20 do
        gfx.drawLine(x, 0, x, 240)
    end
    for y = 0, 240, 20 do
        gfx.drawLine(0, y, 400, y)
    end
    gfx.drawTextAligned("custom menu image", 200, 110, kTextAlignment.center)
    gfx.unlockFocus()
    return img
end

local function toggleCustomMenuImage()
    customMenuImageOn = not customMenuImageOn
    if customMenuImageOn then
        if customMenuImage == nil then
            customMenuImage = buildCustomMenuImage()
        end
        playdate.setMenuImage(customMenuImage, 0)
        record("setMenuImage: custom image on")
    else
        playdate.setMenuImage(nil)
        record("setMenuImage: cleared")
    end
end

local heldFrames = {}

local function repeatFire(button, fn, initialDelay, repeatInterval)
    initialDelay = initialDelay or 20
    repeatInterval = repeatInterval or 4
    if playdate.buttonJustPressed(button) then
        heldFrames[button] = 0
        fn()
    elseif playdate.buttonIsPressed(button) then
        local held = (heldFrames[button] or 0) + 1
        heldFrames[button] = held
        if held >= initialDelay and (held - initialDelay) % repeatInterval == 0 then
            fn()
        end
    else
        heldFrames[button] = 0
    end
end

function playdate.update()
    repeatFire(playdate.kButtonUp, removeLastDynamicItem)
    repeatFire(playdate.kButtonDown, addDynamicItem)
    if playdate.buttonJustPressed(playdate.kButtonB) then
        runItemApiChecks()
    end
    if playdate.buttonJustPressed(playdate.kButtonA) then
        toggleCustomMenuImage()
    end

    gfx.clear()
    gfx.drawText("menu redirect test", 10, 10)
    gfx.drawText("open the system menu and try all 8 items", 10, 30)
    gfx.drawText("up/down: remove/add dynamic item  B: item api checks", 10, 44)
    gfx.drawText("A: toggle custom menu image", 10, 58)
    local y = 76
    for i = #log, 1, -1 do
        gfx.drawText(log[i], 10, y)
        y += 16
    end
end
