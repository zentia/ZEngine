#!/usr/bin/env python3
"""Write the AnimatorController JSON for the player's locomotion states."""
import json
import os
import sys

DATA = "asset/objects/character/player/components/animation/data/"
WALK = DATA + "W2_CrouchWalk_Aim_F_Loop_IP.animation_clip.json"
RUN = DATA + "Run_Cycle_Loop_IP.animation_clip.json"
MAP = DATA + "anim.skeleton_map.zasset"


def state(name, clip, length, speed=1.0):
    return {"name": name, "clip_file_path": clip, "anim_skel_map_path": MAP,
            "wrap_mode": 0, "speed": speed, "clip_length": length, "events": [],
            "pos_x": 0.0, "pos_y": 0.0}


def transition(a, b, param, mode, threshold, duration):
    return {"from_state": a, "to_state": b,
            "conditions": [{"parameter": param, "mode": mode, "threshold": threshold}],
            "duration": duration, "has_exit_time": False, "exit_time": 0.0, "priority": 0}


def main():
    # 0 idle (walk clip held at frame 0), 1 walk, 2 run
    ctrl = {
        "parameters": [
            {"name": "speed", "type": 0, "default_float": 0.0, "default_int": 0, "default_bool": False},
        ],
        "states": [
            state("idle", WALK, 0.76667, 0.0),   # speed 0 => hold at frame 0
            state("walk", WALK, 0.76667),
            state("run", RUN, 0.6),
        ],
        "transitions": [
            transition(0, 1, "speed", 2, 0.02, 0.12),   # > 0.02 -> walk
            transition(1, 0, "speed", 3, 0.02, 0.15),   # < 0.02 -> idle
            transition(1, 2, "speed", 2, 0.65, 0.15),   # > 0.65 -> run
            transition(2, 1, "speed", 3, 0.65, 0.2),    # < 0.65 -> walk
        ],
        "default_state": 0,
    }
    dst = sys.argv[1] if len(sys.argv) > 1 else "/tmp/player.animator_controller.json"
    with open(dst, "w", encoding="utf-8") as f:
        json.dump(ctrl, f, ensure_ascii=False, indent=2)
    print("wrote", dst)


if __name__ == "__main__":
    main()
