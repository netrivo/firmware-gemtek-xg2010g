# Save the installed apps before a firmware upgrade that keeps the settings.
# sysupgrade also collects the file list for plain backups; IMAGE is empty then.
app_layer_save() {
	[ -n "$IMAGE" ] && [ "$TEST" != 1 ] && grep -q ' /apps ' /proc/mounts || return 0
	v "Saving installed apps..."
	/usr/sbin/app-layer save >&2 && return 0
	echo "Could not save the installed apps, storage may be full. Remove apps you do not need." >&2
	# Not "return": sysupgrade may ignore it, and the apps would be lost
	rm -f "$CONFFILES"
	exit 1
}
append sysupgrade_init_conffiles app_layer_save
