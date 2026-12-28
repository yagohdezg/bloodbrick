# The window (`bloodbrick-app`) and the command line with the MCP server (`bloodbrick`).
{
  lib,
  stdenv,
  blood,
  imagemagick,
  lld,
  makeDesktopItem,
  copyDesktopItems,
  patchelf,
}:
stdenv.mkDerivation {
  pname = "bloodbrick";
  version = builtins.head (
    builtins.match ".*version: \"([^\"]+)\".*" (builtins.readFile ../package.blood)
  );

  src = lib.fileset.toSource {
    root = ../.;
    fileset = lib.fileset.unions [
      ../app
      ../src
      ../package.blood
      ../package.lock
      ../workspace.blood
    ];
  };

  nativeBuildInputs = [
    blood.compiler
    blood.cc
    copyDesktopItems
    imagemagick
    lld
    patchelf
  ];

  env = {
    BLOOD_CC = "${blood.cc}/bin/clang";
    BLOOD_TOOLCHAIN = "local";
    # The same on every machine, as in the Windows build.
    BLOOD_CPU = "x86-64-v3";
  };

  buildPhase = ''
    runHook preBuild
    export HOME=$TMPDIR XDG_CACHE_HOME=$TMPDIR/cache BLOOD_PKG_CACHE=$TMPDIR/packages
    # Blood only trusts packages of its own user.
    cp -r --no-preserve=mode,ownership ${blood.packages} $BLOOD_PKG_CACHE
    chmod -R go= $BLOOD_PKG_CACHE
    blood build --frozen bloodbrick.main -o bloodbrick
    blood build --frozen bloodbrick_app.main -o bloodbrick-app
    runHook postBuild
  '';

  desktopItems = [
    (makeDesktopItem {
      name = "bloodbrick";
      desktopName = "Bloodbrick";
      comment = "House design with agents";
      exec = "bloodbrick-app %f";
      icon = "bloodbrick";
      categories = [
        "Graphics"
        "Engineering"
      ];
      startupWMClass = "bloodbrick";
    })
  ];

  installPhase = ''
    runHook preInstall
    install -Dt $out/bin bloodbrick bloodbrick-app
    magick app/assets/bloodbrick.ico icon-%d.png
    for icon in icon-*.png; do
      install -D $icon $out/share/icons/hicolor/$(magick identify -format %wx%h $icon)/apps/bloodbrick.png
    done
    runHook postInstall
  '';

  # `wgpu-native` opens Vulkan by its name while running: naming it here is what makes it found.
  postFixup = ''
    patchelf --add-needed libvulkan.so.1 --set-rpath ${lib.makeLibraryPath blood.libraries} $out/bin/bloodbrick-app
  '';

  meta = {
    description = "House design engine for agents, with a desktop app";
    homepage = "https://github.com/yagohdezg/bloodbrick";
    platforms = [ "x86_64-linux" ];
    mainProgram = "bloodbrick-app";
  };
}
