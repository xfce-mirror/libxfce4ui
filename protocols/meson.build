wayland_protocols_generated_sources = []

protocols = {
  'ext-data-control-v1': wayland_protocols_dir / 'staging' / 'ext-data-control' / 'ext-data-control-v1.xml',
  'xdg-activation-v1': wayland_protocols_dir / 'staging' / 'xdg-activation' / 'xdg-activation-v1.xml',
  'xx-hotkey-v1': 'xx-hotkey-v1.xml',
}

foreach name, file : protocols
  client_header = custom_target(
    '@0@-client-header'.format(name),
    input: file,
    output: '@0@-client.h'.format(name),
    command: [wayland_scanner_bin, 'client-header', '@INPUT@', '@OUTPUT@'],
  )

  private_code = custom_target(
    '@0@-private-code'.format(name),
    input: file,
    output: '@0@.c'.format(name),
    command: [wayland_scanner_bin, 'private-code', '@INPUT@', '@OUTPUT@'],
  )

  wayland_protocols_generated_sources += [client_header, private_code]
endforeach
