"""Drive the shared C ABI with two ordered lanes using only public symbols."""
import sys
from proximitylink import Host, SDK

sdk = SDK(sys.argv[1])
application = "dd01d150-6c70-4d73-9531-2fd5a804e4cb"
with Host(sdk, application) as a, Host(sdk, application) as b:
    left, right = a.attach(True, 20, 244), b.attach(False, 244, 20)
    # Pump enough 20-byte prefixes for the larger v2 credentials. This bounded
    # virtual-clock window stays below the SDK's unchanged handshake timeout.
    for _ in range(4096):
        a.step(1)
        b.step(1)
        for tx, rx in ((left, right), (right, left)):
            if chunk := tx.peek():
                rx.feed(chunk)
                tx.commit(len(chunk))
        if a.peers() and b.peers():
            break
    assert len(a.peers()) == len(b.peers()) == 1
    assert not a.peers()[0].verified
    peer = a.peers()[0]
    transfer = a.send_text(peer, "Installed C ABI smoke")
    for _ in range(4096):
        a.step(1)
        b.step(1)
        for tx, rx in ((left, right), (right, left)):
            if chunk := tx.peek():
                rx.feed(chunk)
                tx.commit(len(chunk))
        if a.transfer(peer, transfer).state == 5:
            break
    assert a.transfer(peer, transfer).state == 5
    left.close()
    assert not a.peers()
