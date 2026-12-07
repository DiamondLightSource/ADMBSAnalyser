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
    LOAD_RP_DEFAULT     Loads the default RegionParam values
    DET_OFF             Turn the detector off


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
    Parameter       Type            Values                  Settable?   Notes
    acqMode         Enum            Fixed, Swept, Dither    Y
    actScans        Unsigned Int
    addFms          Unsigned Int                            Y
    dateNum         Boolean
    dbl10           Double
    centreKe*       Float                                   Y
    comment1        String
    deflX           Double                                  Y
    deflY           Double                                  Y
    dithSteps       Unsigned Int ​                           Y
    endKe           Double                                  Y
    firstEnergy     Double
    fitting         Enum            NONE, GAUSSIAN, FERMI
    frames          Unsigned Int                            Y
    generatedName   String
    ​keIncrement     Double ​
    lensMode        Enum            L4Ang0d6, L4Ang0d8,     Y
                                    L4Ang1d6, L4Ang3d9,
                                    L4Spat5
    locDet          Boolean
    nameString      String
    numScans        Unsigned Int                            Y
    numSteps        Unsigned Int    1 - 8192                Y​
    passEnergy      Enum            PE001, PE002,           Y
                                    PE005, PE010,
                                    PE020, PE030,
                                    PE050, PE100,
                                    PE200
    regName         String​ ​                                 Y​
    ​regNum          Unsigned Int
    relativePath    String
    spin            Boolean
    spinOffset      Double​                                  Y
    startKe         Double                                  Y
    startTime       String                                  Y
    stepSize        Float           >0                      Y
    totSteps        Unsigned Int
    width           Double​
    startX          Integer         >0                      Y
    startY          Integer         >0                      Y
    endX            Integer         >0                      Y
    endY            Integer         >0                      Y
    numSlice        Integer         >0​                      Y
    Discr           Integer         >0
    adcMask​         Integer         >0
    adcOffset       Integer         >0
    pCntType        Integer         >0
    pcMask          Integer         >0​
    softBinX        Integer         >0​                      Y
    softBinY        Integer​         >0​                      Y
    EScaleMult      Integer
    EScaleMax       Integer
    EScaleMin       Integer
    YScaleMult      Integer
    YScaleMax       Integer
    YScaleMin       Integer
    XScaleMult      Integer
    XScaleMax       Integer
    XScaleMin       Integer
    PsuMode         Enum
    OverRArr        Boolean array
    OverRange       Boolean
    state           Integer                                             Combines       
                                                                        MOVINGFlag,
                                                                        AcqIdle

