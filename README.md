<pre>

                         ________ _       ___       ___  __
                        / ____/ /| |     / / |     / / |/ /
                       / __/ / / | | /| / /| | /| / /|   /
                      / /___/ /__| |/ |/ / | |/ |/ //   |
                     /_____/_____/__/|__/  |__/|__//_/|_|


                                  Version 0.1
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

 ELWWX needs the HTTP Client (GALHTTP). Unzip the archive to your BBS
 server directory, add the module to your menu, edit ELWWX.MSG to taste
 (set WXBBSLOC to your own city!), and start the BBS.

 The weather pictures are ordinary messages in ELWWX.MSG (WXTCLRD, WXTRAND
 and so on, a D or N on the end for day or night). Each is 9 columns by 5
 rows. Change them however you like, but keep every row 9 columns wide.
 Restart the BBS after changing ELWWX.MSG.

 Weather data comes from open-meteo.com (free for non-commercial use, with
 attribution). Please keep the "Data: open-meteo.com" credit in the forecast.

## MODULE HISTORY

 v0.1  December 2026. Rick Hadsall. First version.

## LICENSE

 This project is licensed under the AGPL v3. Additional terms apply to
 contributions and derivative projects. Please see the LICENSE file for
 more details.

## CONTRIBUTING

 We welcome contributions from the community. By contributing, you agree to the
 terms outlined in the CONTRIBUTING file.

## CREATING A FORK

 If you create an entirely new project based on this work, it must be licensed
 under the AGPL v3, assign all right, title, and interest, including all
 copyrights, in and to your fork to Rick Hadsall and Elwynor Technologies, and
 you must include the additional terms from the LICENSE file in your project's
 license.
