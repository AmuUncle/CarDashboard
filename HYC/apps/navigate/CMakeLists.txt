# Navigate: an app on figOS's public API and nothing else.
idf_component_register(SRCS "navigate.c" "navigate_minimal.c" "navigate_lane3.c" "navigate_icon.c" INCLUDE_DIRS "." REQUIRES figos)
