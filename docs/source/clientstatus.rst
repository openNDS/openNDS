The Client Status/CPI (Captive Portal Information) Page
#######################################################

If the client is redirected by the CPI (RFC 8910) process, this page is displayed.

This page is also accessible by any connected client at the default url:

http://status.client

**If the client is not authenticated**, then this page is also known as the Error511 page, as it serves to the client the "511 Network Authentication Required" html status code and a button is displayed to allow the client to log in.

**If the client is authenticated**, a page is served showing the gateway name, the time left, and the data downloaded and uploaded. When a direction has a quota, that row shows a bar and the amount used of the allowance, instead of a plain number. Amounts under 1 MB are shown in KB. It has a Terms of service link and a "Log out" button.

**If the client is not authenticated**, the "Continue" button lets the client log in straight away, without waiting for the client device to notice the portal.

In v12 openNDS makes these pages itself, in the visitor's language (see :doc:`pages`). The v11 "Advanced Status" details are not shown.

The URL used to access this page can be changed by setting the config option gatewayfqdn.

For best results it is recommended that gatewayfqdn is set to two words separated by a single period eg in OpenWrt:

	``option gatewayfqdn 'my.status'``

 ***Disable GatewayFQDN*** by setting the option to 'disable'
 ie:

 ``option gatewayfqdn 'disable'``

 **Warning** - if enabled, services on port 80 of the gateway will no longer be accessible (eg the OpenWrt Luci AdminUI)


Custom Status Page
******************
The default client status and 511 pages are built in.

A custom script can make these pages instead. Set the configuration option "statuspath" to the script, and make sure it is flagged as executable::

    option statuspath '/mycustomscripts/custom_client_params.sh'

The script is called with two arguments: ``status`` or ``err511``, and the client IP address. It prints the html page.

The v11 script is in the openNDS source as community/statuspath/client_params.sh, and is a good place to start. It uses the legacy helper /usr/lib/opennds/libopennds.sh, and can show custom files and images (fas_custom_images_list and fas_custom_files_list).

Custom status page scripts are supported in v12 but are deprecated.

Setting statuspath to '/usr/lib/opennds/client_params.sh' (the v11 default) gives the built-in pages, so an old config keeps working.
