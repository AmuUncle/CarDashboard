# Robot: an app on figOS's public API, with the ported MIT robot_face C library alongside it.
idf_component_register(SRCS "robot.c" "robot_icon.c"
                            "robot_face/src/robot_face.c" "robot_face/src/robot_face_draw.c" "robot_face/src/robot_face_emoji.c"
                            "robot_face/src/robot_face_model.c" "robot_face/src/robot_face_noise.c"
                            "robot_face/src/robot_face_overlays.c" "robot_face/src/robot_face_presets.c"
                       INCLUDE_DIRS "." "robot_face/include" "robot_face/src"
                       REQUIRES figos)
