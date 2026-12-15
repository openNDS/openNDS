#!/bin/sh
#Copyright (C) The openNDS Contributors 2004-2022
#Copyright (C) BlueWave Projects and Services 2015-2026
# SPDX-License-Identifier: GPL-2.0-or-later

# This is a stub for a custom binauth script.
# openNDS only runs a custom binauth script when option custombinauth_enable is 1 (the default is 0,
# so it is never run). Once enabled, openNDS runs it each time BinAuth is called, unless the client
# has already been refused (for example by reauth_interval).
# As installed it does nothing, as it is a template.
#
# It is run with /bin/sh, in a shell of its own. Anything it prints is ignored.
#
# This script can change these variables, and openNDS uses what they hold when it ends:
# exitlevel (0 allow, 1 deny), sessiontimeout (minutes), upload_rate, download_rate (kb/s),
# upload_quota, download_quota (kB), idletimeout (minutes, 0 for the global authidletimeout),
# and loginfo (the line written to binauthlog).
#
# "exit 1" also denies. "exit 0" allows and keeps the values as they were.
# It may run for up to 60 seconds; after that it is stopped and ignored.
#
# $1 and the following arguments are the BinAuth arguments (see the BinAuth documentation).
#
# The functions write_to_syslog (uses $syslogmessage and $debuglevel) and
# write_log (uses $loginfo, $logname and $date_inhibit) can be used.
#
# The following variables are set by openNDS and can be used in any custom code added below:
# action
# authlog
# cidfile
# client_if
# client_if_string
# client_mac
# client_meshnode
# client_zone
# clientmac
# custom
# custombinauthpath
# customdata
# download_quota
# download_rate
# exitlevel
# fulllog
# idletimeout
# local_mesh_if
# log_mountpoint
# logdir
# loginfo
# mountpoint
# ndspid
# sessiontimeout
# upload_quota
# upload_rate
#
# If the client has a client data file, all of its variables are set too, for example:
# client_type
# clientif
# clientip
# cpi_query
# gatewayaddress
# gatewaymac
# gatewayname
# gatewayurl
# hid
# originurl
# themespec
# version
# and the custom parameters, variables, images and files of a ThemeSpec.

# BinAuth Descriptors:
custombinauth_title="Template"
custombinauth_description="Custom BinAuth Template"

# Add custom code after this line:




