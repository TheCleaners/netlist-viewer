# Building NetlistViewer on MacOS arm 

Please install wxWidgets >= 3.2 and Boost >= 1.83; a recent Xcode is needed for C++23. 

```
   $ brew install boost
   $ brew install wxwidgets

```
Boost libs/headers are assumed to be in standard sytem-wide paths.
Then just run

```
    $ cd <your-path-to-NetlistViewer-sources>/build/macos 
	$ make
    $ sudo make install
    $ NetlistViewer
```