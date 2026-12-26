# SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later

{
  description = "Fleet Defender Gold for Linux";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs = { self, nixpkgs }:
    let
      eachSystem = nixpkgs.lib.genAttrs [ "x86_64-linux" "aarch64-linux" ];
    in {
      packages = eachSystem (system:
        let
          pkgs = nixpkgs.legacyPackages.${system};
          port = pkgs.stdenv.mkDerivation {
            pname = "fleet-defender-port";
            version = "0.1.0";
            src = pkgs.lib.fileset.toSource {
              root = ./.;
              fileset = pkgs.lib.fileset.unions [
                ./CMakeLists.txt ./src ./tests ./third_party
              ];
            };
            nativeBuildInputs = [ pkgs.cmake pkgs.pkg-config pkgs.nasm ];
            buildInputs = [ pkgs.sdl3 pkgs.unicorn pkgs.libglvnd ];
            doCheck = true;
            __EGL_VENDOR_LIBRARY_FILENAMES = "${pkgs.mesa}/share/glvnd/egl_vendor.d/50_mesa.json";
            meta.mainProgram = "fleet-defender-port";
          };
        in {
          default = port;
          inherit port;
        });

      apps = eachSystem (system: {
        viewer = {
          type = "app";
          meta.description = "Inspect Fleet Defender Gold models, terrain and cockpits in OpenGL";
          program = "${self.packages.${system}.port}/bin/fleet-defender-viewer";
        };
      });

      checks = eachSystem (system: { inherit (self.packages.${system}) port; });

      devShells = eachSystem (system: {
        default = nixpkgs.legacyPackages.${system}.mkShell {
          inputsFrom = [ self.packages.${system}.port ];
        };
      });
    };
}
