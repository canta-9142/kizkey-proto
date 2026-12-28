{
  description = "Kizkey context-aware Japanese input prototype";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs =
    { self, nixpkgs }:
    let
      forLinuxSystems = nixpkgs.lib.genAttrs [
        "x86_64-linux"
        "aarch64-linux"
      ];
    in
    {
      packages = forLinuxSystems (
        system:
        let
          pkgs = nixpkgs.legacyPackages.${system};
          kizkey = pkgs.stdenv.mkDerivation {
            pname = "fcitx5-kizkey";
            version = "0.1";

            src = pkgs.lib.fileset.toSource {
              root = ./.;
              fileset = pkgs.lib.fileset.unions [
                ./contextime.py
                ./examples/profiles.json
                ./fcitx5
                ./test_contextime.py
              ];
            };

            nativeBuildInputs = [
              pkgs.cmake
              pkgs.python3
            ];
            buildInputs = [
              pkgs.fcitx5
              pkgs.python3
              pkgs.python3Packages.pybind11
            ];
            cmakeDir = "../fcitx5";

            doCheck = true;
            checkPhase = ''
              runHook preCheck
              (cd .. && python3 -B -m unittest -v)
              runHook postCheck
            '';

            doInstallCheck = true;
            installCheckPhase = ''
              runHook preInstallCheck
              export FCITX_ADDON_DIRS="$out/lib/fcitx5"
              export XDG_DATA_DIRS="$out/share:${pkgs.fcitx5}/share"
              export XDG_CONFIG_HOME="$TMPDIR/kizkey-test-config"
              ctest --output-on-failure
              runHook postInstallCheck
            '';

            meta.mainProgram = "contextime";
          };
        in
        {
          inherit kizkey;
          fcitx5-kizkey = kizkey;
          default = kizkey;
        }
      );

      checks = forLinuxSystems (system: {
        inherit (self.packages.${system}) kizkey;
      });

      devShells = forLinuxSystems (system: {
        default = nixpkgs.legacyPackages.${system}.mkShell {
          inputsFrom = [ self.packages.${system}.fcitx5-kizkey ];
        };
      });

      formatter = forLinuxSystems (system: nixpkgs.legacyPackages.${system}.nixfmt);
    };
}
