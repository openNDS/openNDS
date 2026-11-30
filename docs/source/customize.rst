Customising openNDS
########################

After initial installation, openNDS (NDS) should be working in its most basic mode and client Captive Portal Detection (CPD) should pop up the default Click to Continue page.

Before attempting to customise NDS you should ensure it is working in this basic mode.

NDS reads its configuration file when it starts up but the location of this file varies depending on the operating system.

As NDS is a package that requires hardware configured as an IP router, perhaps the most common installation is using OpenWrt. However NDS can be compiled to run on most Linux distributions, the most common being Debian or one of its popular variants (eg Raspbian).

If NDS is working in the default, post installation mode, then you will have met the NDS dependencies and can now move on to your own customisation.

Rules for Customised Splash Pages
*********************************

It should be noted when designing a custom splash page that for security reasons many client device CPD implementations:

 * Immediately close the browser when the client has authenticated.

 * Prohibit the use of href links.

 * Prohibit downloading of external files (including .css and .js, even if they are allowed in NDS firewall settings).

 * Prohibit the execution of javascript.

The Configuration File
**********************

For all operating systems from openNDS v10.1.0 onwards, the configuration is kept in the file:

  ``/etc/config/opennds``


This file contains a full list of options and can be edited directly. A restart of NDS is required for any changes to take effect.

In the case of OpenWrt though, once you are confident in your configuration requirements you can use UCI to read and set any of the configuration options using simple commands, making this very convenient if making changes from scripts, such as those you may write to use with Binauth and FAS.

For other operating systems you must directly edit the configuration file.

On OpenWrt, to list the full configuration, at the command line type:

.. code-block:: sh

  uci show opennds

To display the Gateway Name, type:

.. code-block:: sh

  uci get opennds.@opennds[0].gatewayname

To set the Gateway Name to a new value, type:

.. code-block:: sh

  uci set opennds.@opennds[0].gatewayname='my new gateway'

To add a new firewall rule allowing access to another service running on port 8888 on the router, type:

.. code-block:: sh

 uci add_list opennds.@opennds[0].users_to_router='allow
 tcp port 8888'

Finally you must tell UCI to commit your changes to the configuration file:

.. code-block:: sh

  uci commit opennds

API Informational files
***********************

A number of API informational files are created on startup and contain useful system information to be used by customisation scripts.

These files are located on the logfile mountpoint in the ndscids folder.
Typically the logfile mountpoint is /tmp or /run depending on the Linux distribution.

The "ndsinfo" file
==================

This file contains the runtime values of gatewayname, gatewayaddress, gatewayfqdn and the openNDS version.

It, and the client data files openNDS writes in the same folder, are shell variable assignments to be read with the shell "." command. Each value is in single quotes, for example ``gatewayfqdn='status.client'``, so a value is always data and never shell code.

The "heartbeat" file
====================

This file contains the timestamp of the last openNDS heartbeat. The file is re-written at the start of every new checkinterval cycle.

``opennds check_heartbeat`` shows the time since the last heartbeat, with exit code 0 if openNDS is alive.

The Legacy Click and Go Splash Page
************************************

*The legacy Click to Continue html splash page was deprecated and disabled at v8.0.0.*

**From v 9.0.0 it has been removed entirely.**

Dynamic Splash Pages
********************

Built-in Pages
==============

From v12, the click to continue page (``option login_option_enabled '1'``, the default) and the name and email login page (``option login_option_enabled '2'``) are built into openNDS. See :doc:`pages`.

Each Continue or login is recorded in the log file /[tmpfs_dir]/ndslog/ndslog.log

Where [tmpfs_dir] is the operating system "temporary" tmpfs mount point.
This will be  /tmp /run or /var and is automatically detected.


Custom Dynamic ThemeSpec Pages
==============================
Custom ThemeSpec page sequences can be added by setting option:

``option login_option_enabled '3'``

and option

``option themespecpath '/path/to/themespec_script'``

Four example ThemeSpec scripts from v11 are in the openNDS source, in community/themespec/theme_v11_examples, with instructions for copying them to the router. They are no longer installed.

Two of them, theme_click-to-continue-custom-placeholders.sh and theme_user-email-login-custom-placeholders.sh, also require custom parameter, variable, image and file lists:

``list fas_custom_parameters_list 'logo_message=openNDS:%20Perfect%20on%20OpenWrt!'``

``list fas_custom_parameters_list 'banner1_message=BlueWave%20-%20Wireless%20Network%20Specialists'``

``list fas_custom_parameters_list 'banner2_message=HMS%20Pickle'``

``list fas_custom_parameters_list 'banner3_message=SeaWolf%20Cruiser%20Racer'``

``list fas_custom_variables_list 'input=phone:Phone%20Number:text;postcode:Home%20Post%20Code:text'``

``list fas_custom_images_list 'logo_png=https://openwrt.org/_media/logo.png'``

``list fas_custom_images_list 'banner1_jpg=https://raw.githubusercontent.com/openNDS/openNDS/v9.0.0/resources/bannerbw.jpg'``

``list fas_custom_images_list 'banner2_jpg=https://raw.githubusercontent.com/openNDS/openNDS/v9.0.0/resources/bannerpickle.jpg'``

``list fas_custom_images_list 'banner3_jpg=https://raw.githubusercontent.com/openNDS/openNDS/v9.0.0/resources/bannerseawolf.jpg'``

``list fas_custom_files_list 'advert1_htm=https://raw.githubusercontent.com/openNDS/openNDS/v9.0.0/resources/bannerpickle.htm'``

Once configured these two example ThemeSpec scripts will download custom image files, a custom html file and inject custom user input forms for phone number and home postcode.

Other Custom Designs
====================
Custom designed dynamically generated ThemeSpec pages are supported using FAS and PreAuth. For details see the FAS and PreAuth chapters.

