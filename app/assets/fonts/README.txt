The typefaces of the app. `node scripts/fonts.mjs` embeds them in the program (app/src/faces.blood).

Inter-Regular.ttf, Inter-Medium.ttf, Inter-SemiBold.ttf
  Inter 4.1, https://github.com/rsms/inter, SIL Open Font License 1.1 (Inter-LICENSE.txt).
  Cut down to Latin with fontTools, which the license allows under the same name because Inter reserves none:
    pyftsubset Inter-Regular.ttf --unicodes="U+0020-007E,U+00A0-017F,U+2010-2015,U+2018-201E,U+2022,U+2026,U+2030,U+2032,U+2033,U+2039,U+203A,U+20AC,U+2122,U+2190-2193,U+2212,U+2215,U+2219,U+221E,U+2248,U+2260,U+2264,U+2265,U+00B2,U+00B3,U+2070-2079,U+2080-2089,U+25CF,U+2713,U+00D7,U+00F7" \
      --layout-features="kern,liga,calt,tnum,pnum,zero,case,ss01,cv11,frac,sups,subs,ccmp,mark,mkmk,locl" --name-IDs="*" --notdef-outline --no-hinting
  Text in other scripts is drawn with a face of the system.

IBMPlexMono-Regular.ttf
  IBM Plex Mono, https://github.com/IBM/plex, SIL Open Font License 1.1 (IBMPlexMono-LICENSE.txt).
  As IBM publishes it: "Plex" is a reserved name, so a cut-down copy could not keep it.
