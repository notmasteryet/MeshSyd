# s3-wio-lora: refuse to build outside its own PlatformIO directory (tools/pio-s3wio).
# Its env rebuilds the Arduino framework libraries with light sleep (custom_sdkconfig); in the shared
# ~/.platformio that would replace the C6 pocket's libraries (one copy per package), and the rebuild from
# inside MeshSyd fails anyway (MeshCore is compiled straight from the submodule). Runs before the platform.
Import("env")
import os

core = os.environ.get("PLATFORMIO_CORE_DIR", "").rstrip("/")
if not core.endswith(".platformio-s3wio"):
    print("\n*** %s: build it with tools/pio-s3wio, e.g.\n***   tools/pio-s3wio run -e %s -t upload\n"
          "*** (its own PlatformIO directory; see variants/s3_wio_epd/README.md)\n" % (env["PIOENV"], env["PIOENV"]))
    env.Exit(1)
