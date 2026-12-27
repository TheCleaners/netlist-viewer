# Building NetlistViewer on Linux

Please install a C++23 compiler, wxWidgets >= 3.2 and Boost >= 1.83 using your Linux package manager (apt, yum, dnf, etc).
E.g. on Ubuntu:

```
   $ sudo apt install -y libwxgtk3.2-dev libboost-graph-dev libboost-serialization-dev
```

The `wx-config` global utility will be used to discover location of wxWidgets header/lib files.
Boost libs/headers are assumed to be in standard sytem-wide paths.

Then just run

```
    $ cd <your-path-to-NetlistViewer-sources>/build/linux 
	$ make
    $ sudo make install
    $ NetlistViewer
```

NOTE: these steps are also part of the CI pipeline of the Github project.