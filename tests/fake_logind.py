#!/usr/bin/python3
"""Fake login manager. Commands on stdin: lock unlock away back sleep wake"""
import sys
from gi.repository import Gio, GLib
state = {'LockedHint': '--locked' in sys.argv, 'Active': True}
SESSION, ROOT = '/org/freedesktop/login1/session/_33', '/org/freedesktop/login1'
node = Gio.DBusNodeInfo.new_for_xml('''<node><interface name="org.freedesktop.login1.Manager">
<method name="GetSession"><arg direction="in" type="s"/><arg direction="out" type="o"/></method></interface>
<interface name="org.freedesktop.login1.Session"><property name="Id" type="s" access="read"/>
<property name="LockedHint" type="b" access="read"/><property name="Active" type="b" access="read"/></interface></node>''')

def on_bus(bus, name):
    bus.register_object(ROOT, node.interfaces[0], lambda *a: a[-1].return_value(GLib.Variant('(o)', (SESSION,))), None, None)
    for path in (SESSION, ROOT + '/session/auto'):
        bus.register_object(path, node.interfaces[1], None,
                            lambda c, s, p, i, k: GLib.Variant('s', '3') if k == 'Id' else GLib.Variant('b', state[k]), None)
    def command(f, _):
        word = f.readline().strip()
        if not word:
            return False
        if word in ('sleep', 'wake'):
            bus.emit_signal(None, ROOT, 'org.freedesktop.login1.Manager', 'PrepareForSleep', GLib.Variant('(b)', (word == 'sleep',)))
        else:
            key, value = {'lock': ('LockedHint', True), 'unlock': ('LockedHint', False), 'away': ('Active', False), 'back': ('Active', True)}[word]
            state[key] = value
            bus.emit_signal(None, SESSION, 'org.freedesktop.DBus.Properties', 'PropertiesChanged',
                            GLib.Variant('(sa{sv}as)', ('org.freedesktop.login1.Session', {key: GLib.Variant('b', value)}, [])))
        return True
    GLib.io_add_watch(sys.stdin, GLib.IO_IN, command)
Gio.bus_own_name(Gio.BusType.SESSION, 'org.freedesktop.login1', 0, on_bus, None, None)
GLib.MainLoop().run()
