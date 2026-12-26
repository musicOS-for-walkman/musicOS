#!/bin/sh
# touch60 rollback - RUN ON THE DEVICE (root).
#
# Unloads touch60.  The built-in ICX driver must NOT be rebound: its remove()
# destroyed a static workqueue and its module_init will not run again, so a
# rebind would queue work on freed memory.  Reboot to let the stock driver
# probe from scratch.
set -e

if rmmod touch60 2>/dev/null; then
	echo "touch60 removed"
else
	echo "touch60 was not loaded"
fi

echo "touch is dead until reboot; rebooting restores the stock driver"

if [ "$1" = "--reboot" ]; then
	reboot
fi
