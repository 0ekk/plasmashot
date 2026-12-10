-- Applied by the Omarchy plugin after PlasmaShot loads and after every config
-- reload. Copy this file and omarchy/bindings.json into
-- ~/.config/plasmashot/omarchy.lua to take full control of both.
if not (hl.plugin and hl.plugin.plasmashot) then return end

-- Keep the settings people pick in the toolbar between captures.
hl.config({ plugin = { plasmashot = { remember_settings = true } } })
