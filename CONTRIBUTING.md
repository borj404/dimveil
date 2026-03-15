## Development setup

```bash
./install.sh         # Initial setup
./build.sh           # Build for development
./build.sh --debug
./build.sh --clean
```

Build output (from project root): `./build/dimveil`

Run with valgrind:

```bash
valgrind --leak-check=full --track-fds=yes --suppressions=dimveil.supp dimveil -p
```

The suppression file filters known false positives from external libraries.

## Code style

- C11 standard
- Indentation: 4 spaces
- Code must compile without warnings
- No memory leaks (verify with valgrind)

## Pull requests

1. Fork and create a feature branch
2. Keep changes focused and minimal
3. Test with segmentation enabled and disabled
4. Submit with a clear description

## Ideas

- Background replacement (solid color or image)
- GPU acceleration
- Wayland/PipeWire support

## Reporting issues

Include:

- OS and version
- Webcam model
- Steps to reproduce
- Error output (if any)
