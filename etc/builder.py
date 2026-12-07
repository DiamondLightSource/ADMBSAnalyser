import xml.dom.minidom
import os
import iocbuilder
from iocbuilder import Substitution, AutoSubstitution, SetSimulation, Device, records, Architecture, IocDataStream
from iocbuilder.arginfo import *
from iocbuilder.modules.asyn import Asyn, AsynPort, AsynIP
from iocbuilder.modules.busy import Busy
from iocbuilder.modules.calc import Calc
from iocbuilder.modules.ADCore import ADCore, ADBaseTemplate, makeTemplateInstance, includesTemplates, NDDataTypes

__all__ = ['ADMBSAnalyser']

@includesTemplates(ADBaseTemplate)
class ADMBSAnalyserTemplate(AutoSubstitution):
    TemplateFile = "detApp.template"

class ADMBSAnalyser(AsynPort):
    """Creates a MB Scientific Electron Analyser detector"""
    Dependencies = (ADCore,)
    # This tells xmlbuilder to use PORT instead of name as the row ID
    UniqueName = "PORT"
    _SpecificTemplate = ADMBSAnalyserTemplate
    def __init__(self, PORT, IPDRIVER, IPDATADRIVER, IPLIVEDATADRIVER,
                 BUFFERS=50, MEMORY=0, PRIORITY=0, STACKSIZE=100000, DEBUG=0, **args):
        # Init the superclass (AsynPort)
        self.__super.__init__(PORT)
        # Update the attributes of self from the commandline args
        self.__dict__.update(locals())
        # Make an instance of our template
        makeTemplateInstance(self._SpecificTemplate, locals(), args)

    # __init__ arguments
    ArgInfo = ADBaseTemplate.ArgInfo + _SpecificTemplate.ArgInfo + makeArgInfo(__init__,
        PORT = Simple('Port name for the detector', str),
        IPDRIVER = Ident('Asyn IP driver to connect to', AsynIP),
        IPDATADRIVER = Ident('Asyn IP driver to connect to for data', AsynIP),
        IPLIVEDATADRIVER = Ident('Asyn IP driver to connect to for live data', AsynIP),
        BUFFERS = Simple('Maximum number of NDArray buffers to be created for plugin callbacks', int),
        MEMORY = Simple('Max memory to allocate, should be maxw*maxh*nbuffer for driver and all attached plugins', int),
        PRIORITY = Simple('The thread priority for the asyn port driver thread', int),
        STACKSIZE = Simple('The stack size for the asyn port driver thread', int),
        DEBUG = Simple('Debug level used to display trace messages (0-5)', int))

    # Device attributes
    LibFileList = ['ADMBSAnalyser']
    DbdFileList = ['ADMBSAnalyser']

    # Template instance initialisation parameters
    def Initialise(self):
        print('# ADMBSAnalyserConfig(portName, AsynIPPort, AsynIPDataPort, AsynIPLivePort, buffers, memory, priority, stackSize, debug)')
        print('ADMBSAnalyserConfig("%(PORT)s", "%(IPDRIVER)s", "%(IPDATADRIVER)s", "%(IPLIVEDATADRIVER)s", \
                                %(BUFFERS)d, %(MEMORY)d, %(PRIORITY)d, %(STACKSIZE)d, %(DEBUG)d)' % self.__dict__)

