// What qtmultimedia's configure would have written.
//
// The public headers include this and then test nothing in it - the features it declares
// are all about backends, which are the plugin's business rather than the API's. It exists
// because qtmultimediaglobal.h includes it unconditionally, and a header that is not there
// stops the build with an error about a file rather than about a feature.
//
// The one thing that would matter is left alone deliberately: which mediaservice plugin
// answers is decided on the television at runtime, and on a webOS set that is
// libqtmultimedia_umedia.so.
