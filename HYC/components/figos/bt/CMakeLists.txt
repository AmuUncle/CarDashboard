# Sources compiled into the figos component (PLAN-013 stage 2).
# This file is included by ../CMakeLists.txt before idf_component_register(); it is not a standalone component.
set(FIG_BT_SRCS
    "bt/fig_bt.c"
    "bt/fig_bt_gatt.c"
    "bt/fig_bt_adv.c"
    "bt/fig_bt_ancs.c")

set(FIG_BT_INCLUDE_DIRS
    "bt/include")
