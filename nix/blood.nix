# Blood, with the version and the checksum written in scripts/blood, and its packages, those of package.lock.
{
  lib,
  stdenv,
  fetchurl,
  autoPatchelfHook,
  runCommand,
  cacert,
  clang,
  fontconfig,
  freetype,
  gitMinimal,
  harfbuzz,
  libxkbcommon,
  vulkan-loader,
  wayland,
  wgpu-native,
  libxcb,
}:
let
  # The value of `name=value` in scripts/blood.
  pin =
    name:
    builtins.head (builtins.match ".*\n${name}=([0-9a-f.]+)\n.*" (builtins.readFile ../scripts/blood));
  version = pin "version";

  libraries = [
    fontconfig
    freetype
    harfbuzz
    libxkbcommon
    vulkan-loader
    wayland
    wgpu-native
    libxcb
  ];

  compiler = stdenv.mkDerivation {
    pname = "blood";
    inherit version;
    src = fetchurl {
      url = "https://github.com/anomalyco/blood/releases/download/v${version}/blood-${version}-linux-x86_64.tar.gz";
      sha256 = pin "sum";
    };
    sourceRoot = ".";
    nativeBuildInputs = [ autoPatchelfHook ];
    buildInputs = [ stdenv.cc.cc.lib ];
    dontStrip = true;
    installPhase = ''
      runHook preInstall
      mkdir -p $out/lib/blood $out/bin
      cp -r . $out/lib/blood
      ln -s $out/lib/blood/blood $out/bin/blood
      runHook postInstall
    '';
  };
in
{
  inherit compiler libraries;

  # What `blood pkg fetch` downloads. After changing package.lock, put here the hash that Nix says it got.
  packages =
    runCommand "blood-packages-${builtins.substring 0 8 (builtins.hashFile "sha256" ../package.lock)}"
      {
        outputHashMode = "recursive";
        outputHash = "sha256-EHIisI31KDFFw851RLCfModRqnEXg3K0/vd8fbcV650=";
        nativeBuildInputs = [
          cacert
          compiler
          gitMinimal
        ];
        src = lib.fileset.toSource {
          root = ../.;
          fileset = lib.fileset.unions [
            ../app/package.blood
            ../package.blood
            ../package.lock
            ../workspace.blood
          ];
        };
      }
      ''
        cp -r --no-preserve=mode $src source && cd source
        export HOME=$TMPDIR BLOOD_PKG_CACHE=$TMPDIR/packages BLOOD_TOOLCHAIN=local
        blood pkg fetch
        # The Git mirror and the locks are not needed to build, and change every time.
        cd $BLOOD_PKG_CACHE
        rm -rf git *.lock
        cp -r . $out
      '';

  # A Clang with the headers and libraries of the window. It carries copies of the headers because, in the C code of a
  # package, Blood only accepts those of the package, of /usr/include and of the folder of the compiler.
  cc = clang.overrideAttrs (old: {
    postFixup = old.postFixup + ''
      mkdir -p $out/include $out/lib
      for d in ${
        lib.concatMapStringsSep " " (x: "${lib.getDev x}/include") (libraries ++ [ stdenv.cc.libc ])
      }; do
        if [ -d $d ]; then cp -rL --no-preserve=mode $d/. $out/include; fi
      done
      cp -rL --no-preserve=mode ${lib.getLib clang.cc}/lib/clang $out/lib/clang
      echo "-idirafter $out/include" > $out/nix-support/libc-cflags
      echo "-resource-dir=$(echo $out/lib/clang/*) -isystem $out/include/freetype2 -isystem $out/include/harfbuzz ${
        lib.concatMapStringsSep " " (x: "-L${lib.getLib x}/lib -Wl,-rpath,${lib.getLib x}/lib") libraries
      } -Wno-unused-command-line-argument" >> $out/nix-support/cc-cflags
    '';
  });
}
