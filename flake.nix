{
  description = "Bloodbrick: design houses with checked geometry";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs =
    { self, nixpkgs }:
    let
      # Blood's Linux compiler needs AVX2. There is one for arm64 too, not tried here.
      system = "x86_64-linux";
      pkgs = nixpkgs.legacyPackages.${system};
      blood = pkgs.callPackage ./nix/blood.nix { };
      bloodbrick = pkgs.callPackage ./nix/bloodbrick.nix { inherit blood; };
    in
    {
      packages.${system} = {
        default = bloodbrick;
        inherit bloodbrick;
        blood = blood.compiler;
      };

      # For `scripts/blood`, also with the window: `scripts/blood build bloodbrick_app.main -o build/bloodbrick-app`.
      devShells.${system}.default = pkgs.mkShellNoCC {
        packages = [
          blood.cc
          pkgs.lld
          pkgs.nodejs
        ];
        BLOOD_BIN = "${blood.compiler}/bin/blood";
        LD_LIBRARY_PATH = pkgs.lib.makeLibraryPath blood.libraries;
      };

      formatter.${system} = pkgs.nixfmt;
    };
}
