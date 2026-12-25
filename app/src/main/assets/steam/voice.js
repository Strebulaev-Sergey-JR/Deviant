// Tells the app whether the page of Steam's chat holds the microphone: that is how it knows that a
// conversation by voice goes on.
(function () {
    'use strict';
    if (window.top !== window || window.__dvTalking) return;
    var streams = [];
    function keep(stream) {
        streams.push(stream);
        return stream;
    }
    window.__dvTalking = function () {
        return streams.some(function (stream) {
            return stream.getAudioTracks().some(function (track) { return track.readyState === 'live'; });
        });
    };
    var devices = navigator.mediaDevices;
    if (devices && devices.getUserMedia) {
        var modern = devices.getUserMedia.bind(devices);
        devices.getUserMedia = function (wanted) { return modern(wanted).then(keep); };
    }
    // Steam's chat asks the old way.
    ['getUserMedia', 'webkitGetUserMedia'].forEach(function (name) {
        var old = navigator[name];
        if (!old) return;
        navigator[name] = function (wanted, done, failed) {
            old.call(navigator, wanted, function (stream) { done(keep(stream)); }, failed);
        };
    });
})();
