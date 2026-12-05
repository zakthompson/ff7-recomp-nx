// ffnx_options.cpp: the two tables of FfnxOptions.java (:43-52 SOUND, :54-72 GAME), values and labels copied.
#include "ffnx_options.hpp"

namespace ff7l::FfnxOptions {
const std::vector<Row> &sound() {
    static const std::vector<Row> rows = {
        {"external_music_volume", "Music", {{"-1", "Default"}, {"100", "100%"}, {"90", "90%"}, {"80", "80%"}, {"70", "70%"}, {"60", "60%"}, {"50", "50%"}, {"40", "40%"}, {"30", "30%"}, {"20", "20%"}, {"10", "10%"}, {"0", "Off"}}, "-1", nullptr},
        {"external_sfx_volume", "Sound effects", {{"-1", "Default"}, {"400", "400%"}, {"300", "300%"}, {"250", "250%"}, {"200", "200%"}, {"175", "175%"}, {"150", "150%"}, {"125", "125%"}, {"100", "100%"}, {"90", "90%"}, {"80", "80%"}, {"70", "70%"}, {"60", "60%"}, {"50", "50%"}, {"40", "40%"}, {"30", "30%"}, {"20", "20%"}, {"10", "10%"}, {"0", "Off"}}, "-1", "Up to 400%: raise it if the music drowns out the effects"},
        {"ffmpeg_video_volume", "Movies", {{"-1", "Default"}, {"400", "400%"}, {"300", "300%"}, {"250", "250%"}, {"200", "200%"}, {"175", "175%"}, {"150", "150%"}, {"125", "125%"}, {"100", "100%"}, {"90", "90%"}, {"80", "80%"}, {"70", "70%"}, {"60", "60%"}, {"50", "50%"}, {"40", "40%"}, {"30", "30%"}, {"20", "20%"}, {"10", "10%"}, {"0", "Off"}}, "-1", nullptr},
        {"external_voice_volume", "Voices", {{"-1", "Default"}, {"100", "100%"}, {"90", "90%"}, {"80", "80%"}, {"70", "70%"}, {"60", "60%"}, {"50", "50%"}, {"40", "40%"}, {"30", "30%"}, {"20", "20%"}, {"10", "10%"}, {"0", "Off"}}, "-1", "With a voice-acting mod"},
        {"external_ambient_volume", "Ambient sounds", {{"-1", "Default"}, {"100", "100%"}, {"90", "90%"}, {"80", "80%"}, {"70", "70%"}, {"60", "60%"}, {"50", "50%"}, {"40", "40%"}, {"30", "30%"}, {"20", "20%"}, {"10", "10%"}, {"0", "Off"}}, "-1", "With an ambient-sound mod"},
        {"ff7_footsteps", "Footsteps", {}, "false", "A footstep sound as you walk in fields"},
        {"enable_voice_music_fade", "Quieter music while a voice plays", {}, "false", "With a voice-acting mod"},
        {"enable_voice_auto_text", "Voiced text boxes close by themselves", {}, "true", "With a voice-acting mod: when the line has been spoken"},
    };
    return rows;
}

const std::vector<Row> &game() {
    static const std::vector<Row> rows = {
        {"external_music_resume", "Music carries on where it left off", {}, "true", "Back on the world map (and other known areas) the music resumes instead of starting again"},
        {"mdef_fix", "Armor counts toward magic defense", {}, "true", "A fix to the original game's formula (FFNx's default)"},
        {"ff7_field_autosize_text_box", "Text boxes fit their text", {}, "false", "In fields, dialogue boxes are sized to the text"},
        // GitHub #96: the shadow map's size (lighting/config.toml's shadowmap_resolution, 4096 by default)
        {SHADOW_KEY, "Shadow detail", {{"-1", "Default (High)"}, {"4096", "High"}, {"2048", "Medium"}, {"1024", "Low"}}, "-1", "With Advanced lighting: Medium or Low draws the shadows faster, with blurrier edges"},
        {"enable_bilinear", "Smooth 3D textures", {}, "false", "Bilinear filtering on models' and menus' textures (the original is sharp pixels)"},
        {"enable_lighting", "Advanced lighting", {}, "false", "FFNx's real-time lighting and shadows on 3D models. Heavier on the GPU: lower the resolution if it slows down"},
        {"ff7r_lighting_off_in_battle", "Advanced lighting off in battles", {}, "false", "With Advanced lighting on: battles are drawn without it (they are the heaviest part), fields and the world map keep it"},
    };
    return rows;
}
}  // namespace ff7l::FfnxOptions
