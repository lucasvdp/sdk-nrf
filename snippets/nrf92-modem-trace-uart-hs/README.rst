.. _nrf92-modem-trace-uart-hs:

nRF92 high-speed modem trace UART snippet (nrf92-modem-trace-uart-hs)
#####################################################################

.. contents::
   :local:
   :depth: 2

Overview
********

This snippet enables modem tracing with the UART trace backend and sends the modem traces over the **UART120** peripheral at 8 Mbd.
Use it instead of the ``nrf92-modem-trace-uart`` snippet when the modem produces trace data faster than a 1 Mbd UART can transfer it, which can cause the modem to drop traces.

Compared to the ``nrf92-modem-trace-uart`` snippet, which uses **UART132** at 1 Mbd, the snippet does the following:

* The EasyDMA of **UART120** reads the trace region directly, so the trace data is not copied through a bounce buffer.
* The UART stays enabled between transfers, to avoid glitches on the TX line.
* The trace backend returns trace memory to the modem every 2 kB, so that bursts of trace data do not fill the trace region.

The snippet uses the same RAM layout and 16 kB trace region as the ``nrf92-modem-trace-uart`` snippet.

Requirements
************

The trace UART is not connected to the interface MCU of the development kit, so you cannot capture the traces over the USB virtual COM port.
Instead, you need a logic analyzer or a USB-UART adapter that supports 8 Mbd, connected to the TX pin **P5.02**.

On the nRF9251 DK, **P5.02** is connected to the external memory by default.
To use **P5.02**, disable the external memory in the Board Configurator app of nRF Connect for Desktop.

The trace tools in nRF Connect for Desktop, such as the Cellular Monitor app, expect traces at 1 Mbd over the virtual COM port of the development kit.
Use nRF Util to capture or decode the traces instead.

Supported boards
****************

* ``nrf9251dk/nrf9251/cpuapp``

Usage
*****

Apply the snippet to the application image when building, for example:

.. code-block:: console

   west build -b nrf9251dk/nrf9251/cpuapp -- -D<image_name>_SNIPPET="nrf92-modem-trace-uart-hs"

To capture the traces with a USB-UART adapter, set the baud rate of the serial port in nRF Util, for example:

.. code-block:: console

   nrfutil trace lte --input-serialport "port=/dev/ttyUSB0,baud_rate=8000000" --output-pcapng trace.pcapng

To decode traces that were captured with a logic analyzer, export the decoded UART bytes to a binary file and use it as input:

.. code-block:: console

   nrfutil trace lte --input-file trace.bin --output-pcapng trace.pcapng
