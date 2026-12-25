# The robot_face library lives under this app (not in the OS): compile its .c files here with the app's flags.
# Freeze APP/APP_B now: they are reused by app_rules for every other app, and APP_OBJS expands later.
R_APP := $(APP)
R_B := $(APP_B)
INC += -I$(R_APP)/robot_face/include -I$(R_APP)/robot_face/src
HDRS += $(wildcard $(R_APP)/robot_face/*/*.h)
APP_OBJS += $(patsubst $(R_APP)/%.c,$(R_B)/%.o,$(wildcard $(R_APP)/*.c) $(wildcard $(R_APP)/robot_face/src/*.c))
$(R_B)/%.o: $(R_APP)/%.c $(HDRS) $(CURDIR)/src/probe.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(FW_FLAGS) $(APP_PROBE) -c $< -o $@
