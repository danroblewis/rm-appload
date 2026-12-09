#include <map>
#include <vector>
#include <QDebug>
#include <QMetaObject>
#include <QPointer>
#include <thread>

#include <sys/types.h>
#include <sys/socket.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <stdlib.h>
#include <fcntl.h>

#include "FBController.h"
#include "common.h"

#define SOCKET_BACKLOG 10
#define RESP_ERR 1
#define RESP_OK 0

namespace qtfb::management {
    class ClientBackend {
    public:
        std::shared_ptr<SharedFramebuffer> framebuffer;
        int shmType = -1;

        std::vector<class ClientConnection *> connections;
    };

    class ClientConnection {
    public:
        int clientFD;
        int fbKey = -1;
    };

    static std::map<FBKey, QPointer<FBController>> framebuffers;
    static std::map<FBKey, ClientBackend*> connections;

    void registerController(FBKey key, QPointer<FBController> controller);
    void unregisterController(FBKey key, const FBController *controller);

    void forwardUserInput(qtfb::FBKey key, const struct qtfb::UserInputContents &input);
    void sendDeviceStateChange(qtfb::FBKey key, const struct qtfb::DeviceStateChangedContents & message);
    void start();
}
