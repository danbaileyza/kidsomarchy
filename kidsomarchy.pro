TEMPLATE = subdirs
SUBDIRS = core kidsd kidsctl kidstime kidstv kidshome workshop tests
kidsd.depends = core
kidsctl.depends = core
kidshome.depends = core
kidstime.depends = core
tests.depends = core
