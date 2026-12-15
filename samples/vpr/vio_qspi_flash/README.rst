.. _vpr_vio_qspi_flash:

VPR VIO QSPI flash
##################

.. contents::
   :local:
   :depth: 2

The sample accesses the on-board QSPI flash from the :term:`Fast Lightweight Processor (FLPR, pronounced “Flipper”)`, using the VIO shift engine to generate the clock and shift the data.
Commands are sent on a single line at 8 MHz, data is read and written on four lines at 128 MHz.
This sample is not intended to be a full flash driver.
It is a showcase of how to implement a QSPI controller on a VPR core.

Application overview
********************

The sample is split into the following parts:

* :file:`src/qspi.c` - SPI mode 0 QSPI controller using the VIO shift engine.
  VTIM counter 0 toggles the clock and outputs a 4-bit frame on every falling edge.
  VTIM counter 1 samples the data pins once per clock period.
  The timing critical receive loop is provided as inline assembly.
* :file:`src/gd25le255e.c` - Commands for the on-board GD25LE255E flash.
* :file:`src/main.c` - The test sequence.

The sample performs the following steps:

1. Reads the JEDEC ID and sets the Quad Enable bit in the volatile status register.
#. Erases the last sector, programs a page with quad page program and reads it back with quad output fast read.
#. Runs a power measurement sequence, printing each step before it starts:

   a. Idle for 1 s.
   #. Read 32 bytes.
   #. Idle for 1 s.
   #. Read 64 KB.
   #. Idle for 1 s.
   #. Deep power-down.

Requirements
************

The sample supports the following development kits and cores:

.. table-from-sample-yaml::

Pin mapping
===========

The flash pins are assigned to the FLPR through the UICR, generated from the ``vpr_launcher`` devicetree overlay.
The FLPR console is moved to UART 1, as the default FLPR UART uses flash pins.

.. list-table::
   :header-rows: 1

   * - Flash pin
     - VIO index
     - GPIO pin
   * - SCLK
     - 0
     - P5.01
   * - HOLD#/RESET# (IO3)
     - 1
     - P5.00
   * - SI (IO0)
     - 2
     - P5.02
   * - WP# (IO2)
     - 3
     - P5.03
   * - SO (IO1)
     - 4
     - P5.04
   * - CS#
     - 5
     - P5.05

Building and running
********************

.. |sample path| replace:: :file:`samples/vpr/vio_qspi_flash`

Build for the FLPR core.
Sysbuild automatically adds the VPR launcher image for the application core:

.. code-block:: console

   west build -b nrf9251dk/nrf9251/cpuflpr
   west flash

Testing
*******

After programming the sample to your development kit, complete the following steps to test it:

1. Connect the device to the computer to access UART 1.
   |serial_port_number_list|
#. |connect_terminal|
#. Observe the test results on the terminal.
#. Optionally, measure the current on the flash supply during the power measurement steps.

Sample output
=============

The sample shows the following output:

.. code-block:: console

   JEDEC ID: c86019 OK (GD25LE255E)
   Quad enable: OK
   Quad write and read at 128 MHz: OK
   Power: idle 1000 ms
   Power: read 32 B
   Power: idle 1000 ms
   Power: read 65536 B
   Power: idle 1000 ms
   Power: deep power-down
