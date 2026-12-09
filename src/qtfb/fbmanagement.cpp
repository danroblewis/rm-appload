#include "fbmanagement.h"
#include "log.h"
#include "common.h"
#include <iostream>
#include <mutex>
#include <chrono>
#include <functional>
#include <future>
/*
My implementation of the shared QT-framebuffer idea works by:
- Having all the clients communicate with the server via a UNIX socket, which governs
  shared memory usage.
- After connecting via the master socket, the client will need to:
  * Define what framebuffer it wants to connect to by ID
  * Define what format it will use for the shared memory.
  After it defines all that, it will receive a global shared-memory key, which will get
  it access to the shared memory region.
- In order to paint data on the screen, the client will write the data into the SHM, then
  send an update request via the unix socket. That will cause the server to read the SHM
  and force a repaint.
- Upon framebuffer detaching, the server will send the client a packet telling it to stop
  writing data to the SHM, and disconnect. The server will delete the shared memory and
  detach everything.
*/

// Guards `connections` and `framebuffers`. A controller unregisters itself (taking this) before it's destroyed, so
// a controller found in `framebuffers` stays alive for as long as this is held.
// Never wait for the GUI thread while holding it: the GUI thread takes it too.
static std::mutex globalBackendsListMutex;
#define SYNCHRONIZE const std::lock_guard<std::mutex> __lock(globalBackendsListMutex)

// Never wait for messages to come through. Not all clients have to be actively waiting for new input.
// If the socket's buffer was to overflow, simply drop the message.
#define SEND(message) send(connection->clientFD, &message, sizeof(message), MSG_DONTWAIT | MSG_NOSIGNAL)

// Needs globalBackendsListMutex.
static void tryToMatchUp(qtfb::FBKey key){
    // Try to find the client in the clients' list
    if(qtfb::management::connections.find(key) == qtfb::management::connections.end()) {
        return; // Client not found
    }
    if(qtfb::management::framebuffers.find(key) == qtfb::management::framebuffers.end()) {
        return; // Framebuffer not found
    }
    // Both of them found! Assign one to another.
    qtfb::management::ClientBackend *backend = qtfb::management::connections[key];
    QPointer<FBController> controller = qtfb::management::framebuffers[key];
    if(!backend->framebuffer || controller.isNull()){
        CERR << "Invalid state: Cannot have an partially-associated connection in the connections map!" << std::endl;
        return;
    }
    controller->associateSHM(backend->framebuffer);
    CERR << "Associated backend <==> framebuffer " << key << std::endl;
    // On assoc. inform all potential clients what the current system state is.
    for(const auto &ref : controller->buildInitialStatePackets()) {
        struct qtfb::ServerMessage outbound = {
            .type = (uint8_t) MESSAGE_DEVICE_STATE_INIT,
            .deviceStateChanged = ref
        };

        for(qtfb::management::ClientConnection *connection : backend->connections)
            SEND(outbound);
    }
}

void qtfb::management::registerController(FBKey key, QPointer<FBController> controller) {
    if(key == -1) return;
    SYNCHRONIZE;
    if(qtfb::management::framebuffers.find(key) != qtfb::management::framebuffers.end()) {
        CERR << "Violation: Tried to attach to an already defined framebuffer (" << key << "). Please change the framebufferID!" << std::endl;
        return;
    }

    CERR << "Registered framebuffer controller ID: " << key << std::endl;
    framebuffers.emplace(key, controller);
    tryToMatchUp(key);
}

void qtfb::management::unregisterController(FBKey key, const FBController *controller) {
    SYNCHRONIZE;
    auto position = qtfb::management::framebuffers.find(key);
    if(position != qtfb::management::framebuffers.end() && position->second.data() == controller) {
        qtfb::management::framebuffers.erase(position);
    }
    CERR << "Unregistered framebuffer controller ID: " << key << std::endl;
}

static bool createSHM(qtfb::management::ClientBackend *connection, int shmType, int width, int height) {
    size_t shmSize;
    QImage::Format format;
    int bpl;

    switch(shmType) {
        case FBFMT_RM2FB:
            shmSize = height * width * 2;
            format = QImage::Format::Format_RGB16;
            bpl = 2 * width;
            break;
        case FBFMT_RMPP_RGB888:
        case FBFMT_RMPPM_RGB888:
        case FBFMT_RMPPURE_RGB888:
            shmSize = height * width * 3;
            bpl = 3 * width;
            format = QImage::Format::Format_RGB888;
            break;
        case FBFMT_RMPP_RGBA8888:
        case FBFMT_RMPPM_RGBA8888:
        case FBFMT_RMPPURE_RGBA8888:
            shmSize = height * width * 4;
            bpl = 4 * width;
            format = QImage::Format::Format_RGBA8888;
            break;
        case FBFMT_RMPP_RGB565:
        case FBFMT_RMPPM_RGB565:
        case FBFMT_RMPPURE_RGB565:
            shmSize = height * width * 2;
            bpl = 2 * width;
            format = QImage::Format::Format_RGB16;
            break;
        default:
            CERR << "Unknown SHM type" << shmType << std::endl;
            return false;
    }
    CERR << "Client is connecting in " << shmType << " mode. Resolution is set to " << width << "x" << height << std::endl;

    auto framebuffer = std::make_shared<qtfb::SharedFramebuffer>();
    int shmKey = rand() & ~0x80000000;
    FORMAT_SHM(shmText, shmKey);
    shm_unlink(shmText);
    int shmFD = shm_open(shmText, O_RDWR | O_CREAT, S_IRUSR | S_IWUSR | S_IRGRP | S_IWGRP | S_IROTH | S_IWOTH);
    if(shmFD == -1) {
        CERR << "Failed to shm_open()!" << std::endl;
        return false;
    }
    framebuffer->key = shmKey; // From here on, the destructor unlinks it.
    if (ftruncate(shmFD, shmSize) == -1) {
        CERR << "Failed to truncate the file!" << std::endl;
        close(shmFD);
        return false;
    }
    void *shm = mmap(NULL, shmSize, PROT_READ | PROT_WRITE, MAP_SHARED, shmFD, 0);
    close(shmFD); // The mapping stays.
    if(shm == MAP_FAILED) {
        CERR << "Failed to mmap() the SHM for framebuffer!" << std::endl;
        return false;
    }
    framebuffer->shm = (unsigned char *) shm;
    framebuffer->size = shmSize;
    // Clear the framebuffer with white pixels:
    memset(framebuffer->shm, 0xFF, shmSize);
    CERR << "Defined SHM (" << shmSize << " bytes) at " << shm << std::endl;
    // We have the SHM defined.
    framebuffer->image = QImage(framebuffer->shm, width, height, bpl, format);
    connection->shmType = shmType;
    connection->framebuffer = std::move(framebuffer);

    return true;
}

static bool createDefaultSHM(qtfb::management::ClientBackend *connection, int shmType) {
    switch(shmType) {
        case FBFMT_RM2FB:
            return createSHM(connection, shmType, RM2_WIDTH, RM2_HEIGHT);
        case FBFMT_RMPP_RGB888:
        case FBFMT_RMPP_RGBA8888:
        case FBFMT_RMPP_RGB565:
            return createSHM(connection, shmType, RMPP_WIDTH, RMPP_HEIGHT);
        case FBFMT_RMPPM_RGB888:
        case FBFMT_RMPPM_RGBA8888:
        case FBFMT_RMPPM_RGB565:
            return createSHM(connection, shmType, RMPPM_WIDTH, RMPPM_HEIGHT);
        case FBFMT_RMPPURE_RGB888:
        case FBFMT_RMPPURE_RGBA8888:
        case FBFMT_RMPPURE_RGB565:
            return createSHM(connection, shmType, RMPPURE_WIDTH, RMPPURE_HEIGHT);
        default:
            return createSHM(connection, shmType, -1, -1);
    }
}

static int handleInitialize(qtfb::management::ClientConnection *connection, qtfb::ClientMessage *inbound, int messageType) {
    SYNCHRONIZE;
    connection->fbKey = inbound->init.framebufferKey;
    if(qtfb::management::connections.find(inbound->init.framebufferKey) != qtfb::management::connections.end()) {
        // If there already exists a backend like that, check if the parameters are the same
        // If they are, this is safe.
        qtfb::management::ClientBackend *backend = qtfb::management::connections[inbound->init.framebufferKey];
        switch(messageType) {
            case MESSAGE_CUSTOM_INITIALIZE:
                if(backend->shmType != inbound->customInit.framebufferType || backend->framebuffer->image.width() != inbound->customInit.width || backend->framebuffer->image.height() != inbound->customInit.height) {
                    return RESP_ERR;
                }
                break;
            case MESSAGE_INITIALIZE:
                if(backend->shmType != inbound->init.framebufferType) {
                    return RESP_ERR;
                }
                break;
            default: return RESP_ERR;
        }
        // It's safe.
        qtfb::ServerMessage outbound = {
            .type = MESSAGE_INITIALIZE,
            .init = {
                .shmKeyDefined = backend->framebuffer->key,
                .shmSize = backend->framebuffer->size,
            },
        };
        SEND(outbound);
        backend->connections.push_back(connection);

        qtfb::FBKey key = connection->fbKey;
        if(qtfb::management::framebuffers.find(key) != qtfb::management::framebuffers.end() ) {
            auto controller = qtfb::management::framebuffers[key];
            if(!controller.isNull()) for(const auto &ref : controller->buildInitialStatePackets()) {
                outbound = {
                    .type = (uint8_t) MESSAGE_DEVICE_STATE_INIT,
                    .deviceStateChanged = ref
                };
                SEND(outbound);
            }
        }

    } else {
        qtfb::management::ClientBackend *newBackend = new qtfb::management::ClientBackend();
        bool result = false;
        switch(messageType) {
            case MESSAGE_CUSTOM_INITIALIZE:
                result = createSHM(newBackend, inbound->customInit.framebufferType, inbound->customInit.width, inbound->customInit.height);
                break;
            case MESSAGE_INITIALIZE:
                result = createDefaultSHM(newBackend, inbound->init.framebufferType);
                break;
        }
        if(!result) {
            delete newBackend;
            return RESP_ERR;
        }
        // Send the SHM key over to the client
        qtfb::ServerMessage outbound = {
            .type = MESSAGE_INITIALIZE,
            .init = {
                .shmKeyDefined = newBackend->framebuffer->key,
                .shmSize = newBackend->framebuffer->size,
            },
        };
        SEND(outbound);
        newBackend->connections.push_back(connection);
        qtfb::management::connections[connection->fbKey] = newBackend;
        tryToMatchUp(connection->fbKey);
    }
    return RESP_OK;
}

static int handleUpdateRegion(QPointer<FBController> controller, qtfb::management::ClientConnection *connection, qtfb::ClientMessage *inbound) {
    int x, y, w, h;
    switch(inbound->update.type) {
        case UPDATE_ALL:
            CERR << "Updated all of framebuffer " << connection->fbKey << std::endl;
            QMetaObject::invokeMethod(controller, [controller]() {
                controller->markedUpdate();
            }, Qt::QueuedConnection);
            break;
        case UPDATE_PARTIAL:
            CERR << "Updated region " << inbound->update.x << " " << inbound->update.y << " " << inbound->update.w << " " << inbound->update.h << " of framebuffer " << connection->fbKey << std::endl;
            x = inbound->update.x, y = inbound->update.y, w = inbound->update.w, h = inbound->update.h;
            QMetaObject::invokeMethod(controller, [controller, x, y, w, h]() {
                controller->markedUpdate(QRect(
                    x,
                    y,
                    w,
                    h
                ));
            }, Qt::QueuedConnection);
            break;
        default:
            CERR << "Unknown update method! " << inbound->update.type << " <-- " << inbound->update.x << " " << inbound->update.y << " " << inbound->update.w << " " << inbound->update.h << " of framebuffer " << connection->fbKey << std::endl;
    }

    return RESP_OK;
}

// The consumer runs with globalBackendsListMutex held: it may only queue work for the GUI thread.
static int invokeOnConnectedFramebuffer(qtfb::management::ClientConnection *connection, std::function<int(QPointer<FBController>)> consumer) {
    if(connection->fbKey == -1){
        CERR << "Cannot update region of an uninitialized connection!" << std::endl;
        return RESP_ERR;
    }
    SYNCHRONIZE;
    if(qtfb::management::framebuffers.find(connection->fbKey) != qtfb::management::framebuffers.end()) {
        QPointer<FBController> controller = qtfb::management::framebuffers[connection->fbKey];
        if(controller.isNull()) {
            return RESP_OK;
        }
        return consumer(controller);
    } else {
        CERR << "Could not find the framebuffer to act upon." << std::endl;
    }
    return RESP_OK;
}

// Runs `action` on the GUI thread, and waits until it has run, so that the client's next message is handled after it.
// Gives up waiting after a second, if the GUI thread is that busy.
static int runOnGUIThreadAndWait(qtfb::management::ClientConnection *connection, std::function<void(FBController *)> action) {
    auto done = std::make_shared<std::promise<void>>();
    std::future<void> finished = done->get_future();
    int status = invokeOnConnectedFramebuffer(connection, [&](QPointer<FBController> controller) {
        FBController *target = controller.data();
        // If the controller is destroyed first, Qt drops this call and the promise with it, which also ends the wait.
        QMetaObject::invokeMethod(target, [target, action, done = std::move(done)]() {
            action(target);
            done->set_value();
        }, Qt::QueuedConnection);
        return RESP_OK;
    });
    done.reset(); // Nothing was queued? Then don't wait for it.
    finished.wait_for(std::chrono::seconds(1));
    return status;
}

static void managementClientThread(int incomingFD) {
    qtfb::management::ClientConnection connection;
    connection.clientFD = incomingFD;

    CERR << "Connection established from client. Sock FD is " << incomingFD << std::endl;
    qtfb::ClientMessage inboundMessage;
    for(;;){
        if(recv(incomingFD, &inboundMessage, sizeof(inboundMessage), 0) < 1) break;
        int status;
        switch(inboundMessage.type) {
            case MESSAGE_INITIALIZE:
            case MESSAGE_CUSTOM_INITIALIZE:
                status = handleInitialize(&connection, &inboundMessage, inboundMessage.type);
                break;
            case MESSAGE_UPDATE:
                status = invokeOnConnectedFramebuffer(&connection, [&](auto controller) {
                    return handleUpdateRegion(controller, &connection, &inboundMessage);
                });
                break;
            case MESSAGE_TERMINATE:
                CERR << "The client requested closing the connection." << std::endl;
                goto close;
            case MESSAGE_SET_REFRESH_MODE: {
                int refresh = inboundMessage.refreshMode;
                if(refresh > 4 || refresh < 0) {
                    CERR << "The client tried to set refresh mode to an undefined value!" << std::endl;
                    status = RESP_ERR;
                    break;
                }
                status = runOnGUIThreadAndWait(&connection, [refresh](FBController *controller) {
                    controller->setRefreshMode(refresh);
                });
                break;
            }
            case MESSAGE_REQUEST_FULL_REFRESH:
                status = runOnGUIThreadAndWait(&connection, [](FBController *controller) {
                    emit controller->requestFullRefresh();
                });
                break;
            default:
                CERR << "Client has tried to send a message with an invalid type: " << inboundMessage.type << std::endl;
                goto close;
        }
        if(status == RESP_ERR) {
            CERR << "Request-specific error. Disconnecting..." << std::endl;
            goto close;
        }
    }
    close: SYNCHRONIZE;
    qtfb::management::ClientBackend *backendToKill = NULL;
    if(connection.fbKey != -1) {
        auto position = qtfb::management::connections.find(connection.fbKey);
        if(position != qtfb::management::connections.end()){
            // There can be more than one backend. Was this the last?
            qtfb::management::ClientBackend *backend = qtfb::management::connections[connection.fbKey];
            auto position2 = std::find(backend->connections.begin(), backend->connections.end(), &connection);
            if(position2 != backend->connections.end()) {
                backend->connections.erase(position2);
            } else {
                CERR << "Cannot erase connection in list!" << std::endl;
            }
            if(backend->connections.empty()) {
                backendToKill = backend; // Delay destruction of the backend to after the (potential) object had dissotiated.
                qtfb::management::connections.erase(position);
            }
        }
    }

    if(connection.fbKey != -1 && backendToKill){
        if(qtfb::management::framebuffers.find(connection.fbKey) != qtfb::management::framebuffers.end()) {
            // The client that died was associated with a framebuffer!
            QPointer<FBController> controller = qtfb::management::framebuffers[connection.fbKey];
            if(!controller.isNull()) {
                // Disassociate. This is only queued: the GUI thread may be painting or handling a touch right now.
                // The controller has its own reference to the memory, and drops it when it gets to this.
                controller->associateSHM(nullptr);
                CERR << "Disassociating framebuffer " << connection.fbKey << std::endl;
            }
        }
    }

    CERR << "Closing client socket " << incomingFD << std::endl;
    close(incomingFD);
    delete backendToKill;
}

qtfb::SharedFramebuffer::~SharedFramebuffer() {
    image = QImage();
    if(shm != nullptr) {
        munmap(shm, size);
    }
    if(key != -1) {
        FORMAT_SHM(shmName, key);
        shm_unlink(shmName);
    }
}

static void managementMainThread(){
    CERR << "In main management thread." << std::endl;
    CERR << "Creating socket..." << std::endl;
    int serverSocket = socket(AF_UNIX, SOCK_SEQPACKET, 0);
    if(serverSocket == -1) {
        CERR << "Failed to initialize the socket!" << std::endl;
        return;
    }
    struct sockaddr_un addr;
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, SOCKET_PATH, sizeof(addr.sun_path) - 1);
    unlink(SOCKET_PATH);
    if (bind(serverSocket, (struct sockaddr *) &addr, sizeof(addr)) == -1) {
        CERR << "Failed to bind the socket!" << std::endl;
        return;
    }
    if(listen(serverSocket, SOCKET_BACKLOG) == -1) {
        CERR << "Failed to listen on the socket! " << errno << std::endl;
        return;
    }
    for(;;) {
        CERR << "Awaiting incoming connections to" << SOCKET_PATH << std::endl;
        int incomingFD;
        if((incomingFD = accept(serverSocket, NULL, NULL)) == -1){
            CERR << "Failed to accept connection on the socket!" << std::endl;
            continue;
        }
        std::thread clientThread(managementClientThread, incomingFD);
        clientThread.detach();
    }
}

void qtfb::management::start(){
    srand(time(NULL));
    std::thread thread(managementMainThread);
    thread.detach();
}

void sendMessage(qtfb::FBKey key, struct qtfb::ServerMessage outbound) {
    SYNCHRONIZE;
    auto position = qtfb::management::connections.find(key);
    if(position != qtfb::management::connections.end()){
        qtfb::management::ClientBackend *backend = position->second;
        for(qtfb::management::ClientConnection *connection : backend->connections) {
            SEND(outbound);
        }
    }
}

void qtfb::management::forwardUserInput(qtfb::FBKey key, const struct qtfb::UserInputContents &input) {
    struct ServerMessage outbound = {
        .type = MESSAGE_USERINPUT,
        .userInput = input
    };
    sendMessage(key, outbound);
}

void qtfb::management::sendDeviceStateChange(qtfb::FBKey key, const struct qtfb::DeviceStateChangedContents &message) {
    struct ServerMessage outbound = {
        .type = (uint8_t) MESSAGE_DEVICE_STATE_CHANGED,
        .deviceStateChanged = message
    };
    sendMessage(key, outbound);
}
