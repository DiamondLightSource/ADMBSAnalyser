A1Soft Server Interface Control Document


====================================
Introduction
====================================
The A1Soft Server enables communication between any client and the GenAcqTE application. The communication between the client and server is via JSON messages over a TCP socket. The server was originally developed alongside an EPICS AreaDetector client but the server is completely contextless and has no EPICS dependency. Please see the A1Soft Server User Manual for details on the design and functioning of the server.


====================================
Message JSON format
====================================
The messages between the client and server consist of a command indicating the desired
action to take, a numeric message ID, and values containing necessary information for that command. Every message will be terminated with a pair of carriage return/line feed characters. Table 1 details the keywords and value type the server expects for the JSON components.

    Table 1: The JSON keywords and values used in messages between the client and
    server. The value of the values keyword shall only be a single string for ACTION
    commands; GET and SET commands may send a comma-separated list or a single
    parameter. For SET commands, the parameter should be a parameter listed in Table
    5.
        Keyword     Value type
        cmd         string
        id          numeric
        values      1.​ [ACTION] String
                    2.​ [GET] (List of) string(s)
                    3.​ [SET] (List of) string(s)
                    parameter:value pair

The server always sends a JSON-formatted response to every message back to the client, with a response indicating the success or failure of the action and the id of the message that is being replied to. The remainder of the response depends on the cmd being responded to: for ACTION commands, the acquisition state is also included as a numeric; for GET and SET commands, a list of parameters, with their values and types, which are linked to the requester parameters is included.

    Table 2: The JSON keywords, values, and their types that may be contained in the
    response message.
    Keyword     Value(s)                                Type
    response    OK/ERROR                                String
    Error       Error description                       String
    id          ID of message being responded to        Integer
    acqState    Current acquisition state (on/off)      Boolean
    values      List of parameters, each consisting     String
                of JSON items: name, value, type 


====================================
Commands and actions
====================================
A full list of allowed commands, a description of each command, and a description of their values is given in Table 3. The GET and SET commands must specify a parameter listed in Table 5. The ACTION commands directly interact with a control on the GenAcqTE Front Panel, or initiate a transfer of data over the data socket. The available ACTIONs are detailed in Table 4.

    Table 3: The supported commands.
    Command     Description                     Values
    GET         Get the value of one or         A comma-separated list of
                more parameter                  parameters or “*” for all parameters
    SET         Set values of one or            A comma-separated list of
                more parameters                 parameters and the new value, as JSON
                                                keyword-value pairs
    ACTION      Perform an action               Supported actions are listed in Table4

    Table 4: The supported actions of the ACTION command.
    Action              Description
    START               Start acquisition
    STOP                Stop acquisition
    GET_IMAGE           Initiate a transfer of the last received image
    GET_ACQ_STATS       Get the current acquired image stats: index and a
                        boolean indicating if acquisition is finished
    DET_OFF             Turn the detector off
    STARTLD             Start LiveData streaming. LiveData is automatically
                        stopped when a START command is issued.


====================================
Data transfer
====================================
When a GET_IMAGE or GET_ACQ_STATS action command is received, a data transfer is
initiated over the data socket. In the case of GET_ACQ_STATS, the data size is zero but the same data header format is written. The data is written as a LabVIEW byte array. A header precedes every image.
Two images are sent with each request. The first is always Image32Main from A1Soft. The second is Image32Main + ImageBuf in Swept mode, or just ImageBuf otherwise. These are referred to as Image1 and Image2, respectively. The header format is:
    - Message start marker: 0xF0F0
    - Frame index
    - Acquisition state
    - Image1 width
    - Image1 height
    - Image1 length
    - Image2 width
    - Image2 height
    - Image2 length
    - Image1
    - Image2


====================================
Supported parameters
====================================
The supported parameters, their type, allowed values, and an indication of if they are read only are shown in Table X. Apart from state, all of the parameters map directly to a parameter or item on the Front Panel of GenAcqTE.

    Table 5: Supported parameters, their types, allowed values, and indication of if they are settable.
    Parameter       Type            Values                      Settable?   Notes
    frames          Unsigned Int    0 - 120                     Y           AcquireTime is its seconds alias (ms / 1000)
    numSteps        Unsigned Int    1 - 8192                    Y           Driver floors values read back below 1 up to 1 at acquisition start
    passEnergy      Enum            PE001, PE002,               Y
                                    PE005, PE010,
                                    PE020, PE030,
                                    PE050, PE100,
                                    PE200
    lensMode        Enum            L4Ang0d6, L4Ang0d8,         Y           Vendor list is representative; actual choices come from LMList and
                                    L4Ang1d6, L4Ang3d9,                     are instrument/config-dependent
                                    L4Spat5
    numScans        Unsigned Int    0 - 10000                   Y           0 = continuous/unlimited acquisition (bypasses the driver's finite-
                                                                             completion check)
    totSteps        Unsigned Int    0 - 100000                              Driver-computed progress total (ADMBSAnalyser_TOT_PROG); no setpoint
                                                                             record, overwritten on every acquisition start
    actScans        Unsigned Int    0 - 10000                               Reset to 0 by the driver when idle, overwritten every stats poll;
                                                                             no setpoint record
    dithSteps       Unsigned Int    0 - 1000000                 Y           Driver only rejects negative values; upper bound is an approximation
                                                                             (confirmed accepted up to ~1,000,000 before a different parameter
                                                                             reports a voltage overrange)
    startKe         Double          -10000 - 10000              Y           Driver bound is an unconfirmed placeholder, never range-checked
    stepSize        Double          > 0.000761                  Y           LabVIEW coerces values below 0.000761 back up to that floor; no
                                                                             known upper limit; only the lower bound is enforced
    endKe           Double          -10000 - 10000              Y           Driver bound is an unconfirmed placeholder, never range-checked
    width           Double          0 - 10000                   Y           Driver bound is an unconfirmed placeholder
    centreKe*       Double          -10000 - 10000              Y           Driver bound does not reflect real LabVIEW behaviour; values over
                                                                             10,000,000 are confirmed accepted; never range-checked
    firstEnergy     Double          0 - 10000                               Driver bound is a placeholder; meaning relative to centreKe/startKe
                                                                             is not independently confirmed; no setpoint record
    deflX           Double          0 - 10000                   Y           Driver bound is an unconfirmed placeholder
    deflY           Double          0 - 10000                   Y           Driver bound is an unconfirmed placeholder
    acqMode         Enum            Fixed, FixedTrigd,          Y           FixedTrigd is treated identically to Fixed/Dither throughout the
                                    Swept, Dither                           driver; only Swept has distinct indexing/pre-image handling
    startX          Integer         0 - 5000                    Y           Driver ceiling is a generous placeholder; no LabVIEW parameter
                                                                             reports the camera's true max resolution
    endX            Integer         0 - 5000                    Y           Same placeholder ceiling as startX
    startY          Integer         0 - 5000                    Y           Same placeholder ceiling as startX
    numSlice        Integer         0 - 1000                    Y           Driver bound is an unconfirmed placeholder
    endY            Integer         0 - 5000                    Y           Same placeholder ceiling as startX
    discr           Integer         0 - 1000                                Driver bound is a placeholder; no setpoint record
    adcMask         Integer         0 - 1000                                Driver bound is a placeholder; no setpoint record
    adcOffset       Integer         0 - 1000                                Driver bound is a placeholder; no setpoint record
    pCntType        Integer         0 - 1000                                Driver bound is a placeholder; no setpoint record
    pcMask          Integer         0 - 1000                                Driver bound is a placeholder; no setpoint record
    softBinX        Integer         0 - 1000                    Y           Aliased to ADBase BinX; recomputes image size on change
    softBinY        Integer         0 - 1000                    Y           Aliased to ADBase BinY; recomputes image size on change
    EScaleMult      Double                                                  Read-only energy-axis scaling value imported from LabVIEW
    EScaleMax       Double                                                  Read-only energy-axis scaling value imported from LabVIEW
    EScaleMin       Double                                                  Read-only energy-axis scaling value imported from LabVIEW
    YScaleMult      Double                                                  Read-only spatial-axis scaling value imported from LabVIEW
    YScaleMax       Double                                                  Read-only spatial-axis scaling value imported from LabVIEW
    YScaleMin       Double                                                  Read-only spatial-axis scaling value imported from LabVIEW
    YScaleName      String          e.g. "X Map Angle(Degrees)"             Axis label for the Y-scale waveform; read-only
    XScaleMult      Double                                                  Read-only spatial-axis scaling value imported from LabVIEW
    XScaleMax       Double                                                  Read-only spatial-axis scaling value imported from LabVIEW
    XScaleMin       Double                                                  Read-only spatial-axis scaling value imported from LabVIEW
    XScaleName      String          e.g. "Y Angle(Degrees)"                 Axis label for the X-scale waveform; read-only
    state           String          STANDBY, RUNNING, MOVING                Parsed case-insensitively into AnalyserState_RBV (0=Standby,
                                    (others treated as busy/                1=Running/other, 2=Moving); drives comparisons against the binary
                                    unknown by the driver)                  data-socket acqState field
    OverRange       Boolean         "0" / "1" (string-encoded)              Hardware over-range warning; imported as a plain string, not
                                                                             parsed or interpreted by the driver
    OverRArr        Boolean array   driver-opaque string                    Imported into an EA parameter only; no dedicated db record, and
                                                                             the driver does not parse its internal format
    PEList          Enum            comma-separated passEnergy choices      Read-only; refreshes PassEnergy's mbbo/mbbi enum strings on change
    LMList          Enum            comma-separated lensMode choices        Read-only; refreshes LensMode's mbbo/mbbi enum strings on change
    AcqModeList     Enum            comma-separated acqMode choices         Read-only; refreshes AcqMode's mbbo/mbbi enum strings on change
    SlitNo          Enum            indices from SlitNoList      Y           mbbo/mbbi enum index synced against SlitNoList
    SlitNoList      Enum            comma-separated slit indices            Read-only; refreshes SlitNo's mbbo/mbbi enum strings on change
    Connection      Enum            e.g. "LowA1L4.txt"           Y           Selects a connection/calibration table file; no setpoint record
                                                                             currently exists in the db despite being settable here
    ConnList        Enum            comma-separated connection              Read-only; imported into an EA parameter only, no dedicated db
                                    table filenames                         record
    MonitorOn       Boolean         "0" / "1" (string-encoded)              Exposed read-only as LiveDataMonitor_RBV (stringin)

