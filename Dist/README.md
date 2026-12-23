<pre>

                         ________ _       ___       ___  __
                        / ____/ /| |     / / |     / / |/ /
                       / __/ / / | | /| / /| | /| / /|   /
                      / /___/ /__| |/ |/ / | |/ |/ //   |
                     /_____/_____/__/|__/  |__/|__//_/|_|


                                  Version 1.02
                    Copyright (c) 2026 Elwynor Technologies
</pre>

## WHAT IS ELWWX?

 ELWWX puts the weather on your board. It uses the free open-meteo.com service
 to show current conditions and a 7 day forecast, in colour ANSI, for the
 caller's own location, for any place they ask for, or for your BBS.

 It looks for the caller's place in their account location field (city and
 state). If you run ELWIPLOC, that field is filled in from the caller's IP
 address, so most callers see their own weather without typing anything.
 When there is no usable location, or it can't be found, ELWWX uses the BBS
 location you set in ELWWX.MSG, so something always shows.

 Units follow the place: Fahrenheit, mph and inches of mercury in the US and
 the few other places that use them, Celsius, km/h and hPa everywhere else.
 Clock times follow local custom too (12 or 24 hour). Callers can toggle
 units with U. You can force METRIC or IMPERIAL for everyone in the MSG file.

## COMMANDS

 /weather           current conditions at your location
 /weather <place>   current conditions somewhere else
 /forecast          7 day forecast at your location (pauses at the end)
 /forecast <place>  7 day forecast somewhere else

 Add ELWWX to a menu and callers get a conditions screen with
 F = forecast (asks which place, ENTER for their own),
 L = look up another place, U = change units, X = exit.
 The forecast is drawn to fit an 80 column by 20 row screen.

## SYSOP SETTINGS

 SysOps (SYSOP or MASTER key) also see S = setup in the module. It changes
 these while the board is running, with no restart:

 BBS location       the place used when a caller has none
 Cache minutes      1 to 120, how long a lookup is kept
 Units              AUTO, METRIC or IMPERIAL

 A value set here is kept in ELWWXCF.DAT and takes the place of the one in
 ELWWX.MSG. Enter - for a setting, or R for all of them, to go back to what
 ELWWX.MSG says, so you can still configure ELWWX the traditional way. Every
 change is noted in the audit trail with the SysOp's User-ID.

## TEXT VARIABLES

 Use these in menus and messages. They show the weather at the caller's
 own location. Until the first lookup finishes they show "--".

 WX_CITY     place name              WX_COND     current conditions
 WX_TEMP     temperature             WX_FEELS    feels-like temperature
 WX_HUM      humidity                WX_WIND     wind direction and speed
 WX_PRESS    pressure                WX_POP      chance of rain today
 WX_HI       today's high            WX_LO       today's low
 WX_SUNRISE  sunrise                 WX_SUNSET   sunset
 WX_DATE     local date              WX_TIME     local time at the place
 WX_UNITS    Celsius or Fahrenheit   WX_VER      module version
 WX_ICON1 to WX_ICON5   the five rows of a 9 column colour weather picture
                        for the current conditions, day or night

## INSTALLATION AND CONFIGURATION

 ELWWX needs TCP/IP and the HTTP Client (GALHTTP). It runs on The Major BBS
 V10, Worldgroup 3.2 and Worldgroup 2 (DOS). Unzip the archive to your BBS
 server directory, add the module to your menu, edit ELWWX.MSG to taste
 (set WXBBSLOC to your own city!), and start the BBS.

 The weather pictures are ordinary messages in ELWWX.MSG (WXTCLRD, WXTRAND
 and so on, a D or N on the end for day or night). Each is 9 columns by 5
 rows. Change them however you like, but keep every row 9 columns wide.
 Restart the BBS after changing ELWWX.MSG. When upgrading, keep your existing
 ELWWXCF.DAT so your online settings stay.

 Weather data comes from open-meteo.com (free for non-commercial use, with
 attribution). Please keep the "Data: open-meteo.com" credit in the forecast.

## MODULE HISTORY

 ELWWX was written by Rick Hadsall of Elwynor Technologies in 2026 for
 The Major BBS v10 and Worldgroup 3.2 and higher.

## LICENSE

 This project is licensed under the AGPL v3. Please see the LICENSE file for
 more details.

 cJSON, included in this project, is Copyright (c) 2009-2017 Dave Gamble and
 cJSON contributors, under the MIT license in cJSON.c and cJSON.h.

 Weather data is provided by open-meteo.com.

## CONTRIBUTING

 We welcome contributions from the community. By contributing, you agree to the
 terms outlined in the CONTRIBUTING file.

## COMPILATION

 This is a Worldgroup 3.2 / Major BBS v10 module. It's compiled using Borland
 C/C++ 5.0 for Worldgroup 3.2. If you have a working Worldgroup 3.2 development
 kit, a simple "make -f ELWWX" should do it! For Major BBS v10, import this
 project folder in the isv/ subtree of Visual Studio 2026, right click the
 project name and choose build! When ready to build for "release", ensure you
 are building for release. For Worldgroup 2 (DOS, 16 bit) it is built with the
 Galacticomm Borland C/C++ 4.52 kit and the same ELWWX.MAK.

 It needs TCP/IP and the HTTP client. Worldgroup 2 and 3.2 need GALDNS and
 GALHTTP installed (a Worldgroup 2 build of GALHTTP is available), and
 Worldgroup 2 also needs the DNS server address (IPNSVR) set in GALDNS.MSG.

 On Worldgroup 2 the weather is fetched over plain http. The https mode of
 GALHTTP (GALSSL) is not available there, but the weather service works fine
 without it.

## PACKING UP

 The DIST folder includes all of the items that should be packaged up in a
 ELWWX.ZIP. When unzipped in a Worldgroup 2, Worldgroup 3.2 or Major BBS V10
 installation folder, it "installs" the module.
