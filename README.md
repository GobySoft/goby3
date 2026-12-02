# goby project

The Goby Underwater Autonomy Project aims to create a unified framework for multiple scientific autonomous marine vehicle collaboration, seamlessly incorporating acoustic, ethernet, wifi, and serial communications. Goby provides a publish/subscribe middleware that operates on the concept of unified Nested Communications, with differing layers for interthread, interprocess, and intervehicle communications.

- Contact Toby (https://github.com/tsaubergine) for information on becoming involved with goby.
- Documentation: https://goby.software/3.0/
- Wiki: https://github.com/GobySoft/goby3/wiki (also see older wiki: https://github.com/GobySoft/goby/wiki)

## goby3 examples

The goby3-examples repository (https://github.com/GobySoft/goby3-examples) is the best place to see working examples. You may fork this project as a starting point for your own projects using Goby3 so you don't need to configure your own build environment by hand.

## compiling goby

See the [Download and Install Goby](https://goby.software/3.0/index.html#autotoc_md110) page.

## versioning and ABI

Goby versions are `MAJOR.MINOR.PATCH`, and the shared libraries' SONAME is `MAJOR.MINOR` (e.g. `libgoby.so.3.8`, packaged as `libgoby3.8`):

- **Patch** releases (3.8.0 → 3.8.1) are ABI backward-compatible: programs built against an earlier release of the same series keep working without a rebuild. New functions may be added.
- **Minor** releases (3.8 → 3.9) may break the ABI, so they get a new SONAME and dependents must be rebuilt.

Note that adding a field to a Protobuf message that Goby compiles changes the layout of its generated C++ class, which is an ABI break.

The `amd64-resolute-abi-check` CircleCI job enforces this on every branch and tag by comparing the build against the latest release of the series set in `CMakeLists.txt`. To run it locally:

```
sudo apt install abigail-tools
./scripts/abi_check.sh
```

If it reports an incompatible change, either avoid the change or start the next minor series by setting `GOBY_VERSION_MINOR` (and `GOBY_VERSION_PATCH` to 0) in `CMakeLists.txt` ahead of its release. Use `--base TAG` to compare against a particular release. Reviewed false positives go in `scripts/abi.supp`.

## goby licensing

please read the COPYING file found in this directory

## contributing to Goby

please read the AUTHORS file found in this directory for instructions on how to contribute to Goby. You can fork the project and use the Github pull request system for submitting bug fixes and new features.

## reporting bugs and other issues

please use the Github issue tracking system to report bugs or inconsistencies in the software or documentation. If you have a fix, this is greatly appreciated as well.

