from mininet.net import Mininet
from mininet.node import Controller, OVSKernelSwitch
from mininet.cli import CLI
from mininet.log import setLogLevel, info
from mininet.link import TCLink

def mpquic_topology():
	net = Mininet(controller=Controller, switch=OVSKernelSwitch, link=TCLink)

	info('***Adding switches (different network paths)\n')
	s1 = net.addSwitch('s1', failMode='standalone')
	s2 = net.addSwitch('s2', failMode='standalone')

	info('***Adding hosts (client and server) \n')
	h1 = net.addHost('h1', ip=None)
	h2 = net.addHost('h2', ip=None)

	info('***Creating links\n')
	net.addLink(h1, s1, bw=100, delay='5ms')
	net.addLink(h2, s1, bw=100, delay='5ms')

	net.addLink(h1, s2, bw=10, delay='50ms')
	net.addLink(h2, s2, bw=10, delay='50ms')

	info('***Starting network\n')
	net.start()

	info('***Configuring ip adresses for multipath communication\n')
	h1.cmd('ifconfig h1-eth0 10.0.1.1 netmask 255.255.255.0')
	h1.cmd('ifconfig h1-eth1 10.0.2.1 netmask 255.255.255.0')

	h2.cmd('ifconfig h2-eth0 10.0.1.2 netmask 255.255.255.0')
	h2.cmd('ifconfig h2-eth1 10.0.2.2 netmask 255.255.255.0')

	info('***Running mininet CLI\n')
	CLI(net)

	info('***Stopping network\n')
	net.stop()

if __name__ == '__main__':
	setLogLevel('info')
	mpquic_topology()
