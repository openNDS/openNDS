How to Compile openNDS
######################

Linux/Unix - Compile in Place on Target Hardware
************************************************

Make sure the development suite for your Linux distribution is installed.

The libmicrohttpd library (MHD) is a dependency of openNDS so compiling and installing this is a prerequisite.

The nftables (nft) package is also a dependency, so should also be installed as a prerequisite.

libuclient and libubox are needed (on OpenWrt they are standard). No php packages are needed on the router for any FAS level.

**First**, create a working directory and "cd" into it.

**Next, Download and un-tar the libmicrohttpd source files.**

You can find a version number for MHD at https://ftp.gnu.org/gnu/libmicrohttpd/

The version number for MHD must not exceed 0.9.70 for versions of openNDS less than 6.0.0

.. code::

 wget https://ftp.gnu.org/gnu/libmicrohttpd/libmicrohttpd-0.9.71.tar.gz
 tar  -xf libmicrohttpd-0.9.71.tar.gz
 cd libmicrohttpd-0.9.71

where "0.9.71" is the MHD version number we are using in this example (use at least this version).

**Now configure and compile:**

.. code::

 ./configure --disable-https
 make
 sudo rm /usr/local/lib/libmicrohttpd*
 sudo make install
 sudo rm /etc/ld.so.cache
 sudo ldconfig -v
 cd ..


**Then proceed to download the opennds source files.**

You can find a release version number for openNDS at https://github.com/openNDS/openNDS/releases

.. code::

 wget https://codeload.github.com/opennds/opennds/tar.gz/v11.2.0
 tar -xf v11.2.0
 cd openNDS-11.2.0
 make
 sudo make install
 sudo systemctl enable opennds

Where "11.2.0" is the openNDS version we are using in this example.

openNDS should now start automatically at boot time.

It can be manually started, restarted, stopped or disabled with the following commands:

.. code::

 sudo systemctl start opennds

 sudo systemctl restart opennds

 sudo systemctl stop opennds

 sudo systemctl disable opennds

The status of openNDS can be checked with the following command (JSON; use ``opennds status table`` for a short human-readable summary, or ``opennds status table full`` for the full table):

.. code::

 sudo opennds status

The status shows the package version and the short git commit the binary was built from (``package_version`` and ``build_commit``). Neither is needed to build openNDS. Pass the package version to make as ``OPENNDS_PACKAGE_VERSION=<version>`` (the OpenWrt package does this). The commit is taken from ``OPENNDS_BUILD_COMMIT`` if it is set, otherwise from the first 7 characters of a file named ``.build_commit`` in the top directory of the source (put there when a source archive is made), otherwise from ``git rev-parse --short=7 HEAD`` if the source is a git checkout. If none of these is known the status shows the version for the package version and an empty commit.

On most Linux distributions you can read the last few entries for openNDS in the system message log with the command:

.. code::

 sudo systemctl status opennds

If openNDS fails to start, check for error messages with the command:

.. code::

 sudo journalctl -e

OpenWrt Package
***************
The OpenWrt package feed supports cross-compiled openNDS packages for all OpenWrt targets. See the "Installing openNDS" section of this documentation. The latest release of openNDS will be found in OpenWrt Snapshots, but will nevertheless be a stable release.

To include openNDS into your OpenWRT image or to create an .ipk
package (similar to Debian's .deb files), you can build an OpenWRT image.

You need a Unix console to enter commands into.

Install the dependencies of the build environment (eg on Debian/Ubuntu):

.. code::

 sudo apt-get install git subversion g++ libncurses5-dev gawk zlib1g-dev build-essential

Build Commands:

.. code::

 git clone https://git.openwrt.org/openwrt/openwrt.git
 cd openwrt

 ./scripts/feeds update -a
 ./scripts/feeds install -a
 ./scripts/feeds uninstall opennds

 git clone git://github.com/opennds/opennds.git
 cp -rf opennds/openwrt/opennds package/
 rm -rf opennds/

 make defconfig
 make menuconfig

At this point select the appropriate "Target System" and "Target Profile"
depending on what target chipset/router you want to build for.
Now select the openNDS package in "Network ---> Captive Portals".

Now compile/build everything:

.. code::

 make


The images and all ipk packages are now inside the bin/ folder.
You can install the openNDS .ipk using `opkg install <ipkg-file>` on the router or just use the whole image.

For details please check the OpenWRT documentation.

### Note for developers

## Build Notes

You might want to use your own source location and not the remote repository.
To do this you need to checkout the repository yourself and commit your changes locally:

.. code::

 git clone git://github.com/opennds/opennds.git
 cd opennds

... apply your changes

.. code::

 git commit -am "my change"

Now create a symbolic link in the openNDS package folder using the absolute path:


.. code::

 ln -s /my/own/project/folder/opennds/.git openwrt/package/opennds/git-src

Also make sure to enable

.. code::

 "Advanced configuration options" => "Enable package source tree override"

in the menu when you do `make menuconfig`.
